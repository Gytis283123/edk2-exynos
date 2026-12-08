
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define __init
#define __exit
struct i2c_driver { int identity; };
static struct i2c_driver synaptics_ts_driver = { 42 };
static int owner;
#define THIS_MODULE (&owner)
static int expected_result, registrations, removals, logs;
static char events[16];
static void event(char c) { size_t n=strlen(events); assert(n+1<sizeof(events)); events[n]=c; events[n+1]=0; }
static int i2c_register_driver(void *module, struct i2c_driver *driver) {
 assert(module==THIS_MODULE && driver==&synaptics_ts_driver && driver->identity==42);
 registrations++; event('R'); return expected_result;
}
static void i2c_del_driver(struct i2c_driver *driver) { assert(driver==&synaptics_ts_driver); removals++; event('D'); }
static void test_pr_info(const char *format, ...) {
 va_list ap; va_start(ap,format);
 if(logs==0) assert(strcmp(format,"A54X_TOUCH register enter\n")==0);
 else { assert(logs==1); assert(strcmp(format,"A54X_TOUCH register return=%d\n")==0); assert(va_arg(ap,int)==expected_result); }
 va_end(ap); logs++; event('L');
}
#define pr_info(...) test_pr_info(__VA_ARGS__)
#define module_init(fn) static int test_init(void) { return fn(); }
#define module_exit(fn) static void test_exit(void) { fn(); }
#define i2c_add_driver(driver) \
	i2c_register_driver(THIS_MODULE, driver)
#define module_driver(__driver, __register, __unregister, ...) \
static int __init __driver##_init(void) \
{ \
	return __register(&(__driver) , ##__VA_ARGS__); \
} \
module_init(__driver##_init); \
static void __exit __driver##_exit(void) \
{ \
	__unregister(&(__driver) , ##__VA_ARGS__); \
} \
module_exit(__driver##_exit);
#define module_i2c_driver(__i2c_driver) \
	module_driver(__i2c_driver, i2c_add_driver, \
			i2c_del_driver)

#ifdef A54X_RAMROOT_TOUCH
static int __init synaptics_ts_driver_init(void)
{
	int ret;

	pr_info("A54X_TOUCH register enter\n");
	ret = i2c_register_driver(THIS_MODULE, &synaptics_ts_driver);
	pr_info("A54X_TOUCH register return=%d\n", ret);
	return ret;
}
module_init(synaptics_ts_driver_init);

static void __exit synaptics_ts_driver_exit(void)
{
	i2c_del_driver(&synaptics_ts_driver);
}
module_exit(synaptics_ts_driver_exit);
#else
module_i2c_driver(synaptics_ts_driver);
#endif

int main(void) {
 const int results[]={0,-11,-12,-16,-22,-517,1};
 for(size_t i=0;i<sizeof(results)/sizeof(results[0]);i++) {
  expected_result=results[i]; registrations=removals=logs=0; events[0]=0;
  assert(test_init()==expected_result); assert(registrations==1 && removals==0);
#ifdef A54X_RAMROOT_TOUCH
  assert(logs==2 && strcmp(events,"LRL")==0);
#else
  assert(logs==0 && strcmp(events,"R")==0);
#endif
  if(expected_result==0) {
   test_exit(); assert(removals==1 && registrations==1);
#ifdef A54X_RAMROOT_TOUCH
   assert(strcmp(events,"LRLD")==0);
#else
   assert(strcmp(events,"RD")==0);
#endif
  }
 }
 puts("PASS registration: unchanged result, owner/driver, one register call, ordered diagnostics and success cleanup");
 return 0;
}
