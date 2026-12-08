// SPDX-License-Identifier: GPL-2.0
/* Retain the real boot display supply while the full panel driver is absent. */
#include <linux/err.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#define A54X_DISPLAY_DEVICE "a54x-boot-display"
#define A54X_DISPLAY_PATH "/samsung_mobile_device/fixed_regulator@3"
#define A54X_DISPLAY_SUPPLY "fixed_regulator_vdd_ddi_1p8"

struct a54x_boot_display {
	struct regulator *rail;
	bool held;
};

static struct platform_device *a54x_display_device;

static int a54x_display_validate_dt(void)
{
	struct device_node *node;
	const char *name;
	int ret = -EINVAL;

	node = of_find_node_by_path(A54X_DISPLAY_PATH);
	if (!node)
		return -ENODEV;
	if (!of_device_is_available(node) ||
	    !of_device_is_compatible(node, "regulator-fixed") ||
	    !of_property_read_bool(node, "regulator-boot-on"))
		goto out;
	if (of_property_read_string(node, "regulator-name", &name) ||
	    strcmp(name, A54X_DISPLAY_SUPPLY))
		goto out;
	ret = 0;
out:
	of_node_put(node);
	return ret;
}

/* get_optional never substitutes a dummy regulator for a missing provider. */
static int a54x_display_acquire(struct a54x_boot_display *display)
{
	int ret;

	display->rail = regulator_get_optional(NULL, A54X_DISPLAY_SUPPLY);
	if (IS_ERR(display->rail)) {
		ret = PTR_ERR(display->rail);
		display->rail = NULL;
		/* The exact validated DT node exists; its provider may arrive later. */
		return ret == -ENODEV ? -EPROBE_DEFER : ret;
	}
	ret = regulator_enable(display->rail);
	if (ret)
		goto put;
	display->held = true;
	return 0;
put:
	regulator_put(display->rail);
	display->rail = NULL;
	return ret;
}

static int a54x_display_release(struct a54x_boot_display *display)
{
	int ret = 0;

	if (display->held) {
		ret = regulator_disable(display->rail);
		display->held = false;
	}
	if (display->rail) {
		regulator_put(display->rail);
		display->rail = NULL;
	}
	return ret;
}

static ssize_t ramroot_status_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	struct a54x_boot_display *display = dev_get_drvdata(dev);
	int enabled;

	if (!display || !display->rail)
		return -ENODEV;
	enabled = regulator_is_enabled(display->rail);
	return sysfs_emit(buf, "held=%u enabled=%d supply=%s\n",
		READ_ONCE(display->held), enabled, A54X_DISPLAY_SUPPLY);
}
static DEVICE_ATTR_RO(ramroot_status);
static struct attribute *a54x_display_attrs[] = {
	&dev_attr_ramroot_status.attr,
	NULL,
};
ATTRIBUTE_GROUPS(a54x_display);

static int a54x_display_probe(struct platform_device *pdev)
{
	struct a54x_boot_display *display;
	int ret, enabled;

	ret = a54x_display_validate_dt();
	if (ret) {
		dev_err(&pdev->dev, "A54X_DISPLAY stage=validate ret=%d\n", ret);
		return ret;
	}
	display = devm_kzalloc(&pdev->dev, sizeof(*display), GFP_KERNEL);
	if (!display)
		return -ENOMEM;
	ret = a54x_display_acquire(display);
	if (ret) {
		dev_err(&pdev->dev, "A54X_DISPLAY stage=acquire ret=%d supply=%s\n",
			ret, A54X_DISPLAY_SUPPLY);
		return ret;
	}
	enabled = regulator_is_enabled(display->rail);
	if (enabled <= 0) {
		int release_ret;

		ret = enabled < 0 ? enabled : -EIO;
		release_ret = a54x_display_release(display);
		dev_err(&pdev->dev,
			"A54X_DISPLAY stage=readback ret=%d enabled=%d release_ret=%d\n",
			ret, enabled, release_ret);
		return ret;
	}
	platform_set_drvdata(pdev, display);
	dev_info(&pdev->dev, "A54X_DISPLAY held=1 enabled=%d supply=%s\n",
		enabled, A54X_DISPLAY_SUPPLY);
	return 0;
}

static int a54x_display_remove(struct platform_device *pdev)
{
	struct a54x_boot_display *display = platform_get_drvdata(pdev);
	int ret = a54x_display_release(display);

	dev_info(&pdev->dev, "A54X_DISPLAY released ret=%d\n", ret);
	return 0;
}

static struct platform_driver a54x_display_driver = {
	.probe = a54x_display_probe,
	.remove = a54x_display_remove,
	.driver = {
		.name = A54X_DISPLAY_DEVICE,
		.dev_groups = a54x_display_groups,
	},
};

static int __init a54x_display_init(void)
{
	int ret = platform_driver_register(&a54x_display_driver);

	if (ret)
		return ret;
	a54x_display_device = platform_device_register_simple(A54X_DISPLAY_DEVICE,
		-1, NULL, 0);
	if (IS_ERR(a54x_display_device)) {
		ret = PTR_ERR(a54x_display_device);
		platform_driver_unregister(&a54x_display_driver);
		return ret;
	}
	return 0;
}

static void __exit a54x_display_exit(void)
{
	platform_device_unregister(a54x_display_device);
	platform_driver_unregister(&a54x_display_driver);
}

module_init(a54x_display_init);
module_exit(a54x_display_exit);
MODULE_DESCRIPTION("A54x boot display supply consumer for the minimal RAM root");
MODULE_AUTHOR("A54x minimal Linux bring-up");
MODULE_LICENSE("GPL");
