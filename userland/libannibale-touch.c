/*
 * libannibale-touch.dylib: the touch screen of a Darwin program, for the mars port.
 *
 * Darwin expects touches from Apple's multitouch driver through IOHIDFamily, which this port
 * does not have. The kernel driver for the phone's FocalTech controller posts samples on
 * /dev/annibale-touch (bsd/sys/annibale_input.h); code of ours inside backboardd -- the HID
 * event server -- reads them and synthesizes the events that driver would have sent, through
 * IOKit's HID event system (private API, no public header on Darwin).
 *
 * The approach is the one of the sibling hackios-mars port (userland/src/inject.c, which runs
 * on iOS 16.5 on the same phone): a "virtual" HID service of the built-in touch screen kind,
 * and a digitizer event per sample. This file is written for the mars tree; the record layout
 * and the event codes are the kernel's (sys/annibale_input.h).
 *
 * Injected into backboardd with DYLD_INSERT_LIBRARIES by the kernel's exec_inject (the same
 * channel that loads libannibale-sbmetal-experiment.dylib); the constructor checks the program
 * name and does nothing anywhere else. The private symbols are resolved at run time: on a
 * userland where one of them is gone, the touch screen is not made, and backboardd -- into
 * which this library is loaded -- goes on.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <os/log.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

/* ---- what the kernel posts ---------------------------------------------------------------- */

#define ANNIBALE_TOUCH_DEVICE   "/dev/annibale-touch"

#define ANNIBALE_TOUCH_DOWN     1
#define ANNIBALE_TOUCH_MOVE     2
#define ANNIBALE_TOUCH_UP       3
#define ANNIBALE_BUTTON_DOWN    4
#define ANNIBALE_BUTTON_UP      5

#define ANNIBALE_BUTTON_LOCK    1
#define ANNIBALE_BUTTON_VOLUME_UP 2
#define ANNIBALE_BUTTON_VOLUME_DOWN 3
#define ANNIBALE_BUTTON_HOME    4

struct annibale_touch {
	uint64_t time;
	uint32_t type;
	uint32_t finger;
	uint32_t x, y;                  /* 0 = left/top edge, 65535 = right/bottom edge */
};

/* ---- IOKit's HID event system, the part without a public header ---------------------------- */

typedef struct __IOHIDEvent *IOHIDEventRef;
typedef struct __IOHIDEventSystemClient *IOHIDEventSystemClientRef;
typedef struct __IOHIDServiceClient *IOHIDServiceClientRef;

/* IOHIDVirtualServiceClientCallbacksV2 */
struct virtual_service_callbacks {
	uint64_t version;               /* 2 */
	void (*notification)(void *target, void *refcon, IOHIDServiceClientRef service, uint32_t type, CFDictionaryRef property);
	Boolean (*setProperty)(void *target, void *refcon, IOHIDServiceClientRef service, CFStringRef key, CFTypeRef value);
	CFTypeRef (*copyProperty)(void *target, void *refcon, IOHIDServiceClientRef service, CFStringRef key);
	IOHIDEventRef (*copyEvent)(void *target, void *refcon, IOHIDServiceClientRef service, uint32_t type, IOHIDEventRef matching, uint32_t options);
	int (*setOutputEvent)(void *target, void *refcon, IOHIDServiceClientRef service, IOHIDEventRef event);
	CFTypeRef (*copyMatchingEvent)(void *target, void *refcon, IOHIDServiceClientRef service, CFDictionaryRef matching);
};

static IOHIDEventSystemClientRef (*hid_client_create)(CFAllocatorRef, int, CFDictionaryRef);
static void (*hid_client_schedule)(IOHIDEventSystemClientRef, dispatch_queue_t);
static IOHIDServiceClientRef (*hid_virtual_create)(IOHIDEventSystemClientRef, CFDictionaryRef,
    const struct virtual_service_callbacks *, void *, void *);
static Boolean (*hid_virtual_remove)(IOHIDServiceClientRef);
static Boolean (*hid_virtual_dispatch)(IOHIDServiceClientRef, IOHIDEventRef);
static IOHIDEventRef (*hid_event_digitizer)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
    double, double, double, double, double, double, Boolean, Boolean, uint32_t);
static IOHIDEventRef (*hid_event_finger)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, uint32_t, double, double, double,
    double, double, Boolean, Boolean, uint32_t);
static IOHIDEventRef (*hid_event_keyboard)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, Boolean, uint32_t);
static void (*hid_event_append)(IOHIDEventRef, IOHIDEventRef, uint32_t);
static void (*hid_event_set_int)(IOHIDEventRef, uint32_t, CFIndex);

#define HID_CLIENT_SIMPLE               4
#define HID_CLIENT_RATE_CONTROLLED      3
#define HID_PAGE_DIGITIZER              0x0d
#define HID_USAGE_TOUCH_SCREEN          0x04
#define HID_PAGE_CONSUMER               0x0c
#define HID_USAGE_CONSUMER_CONTROL      0x01
#define HID_USAGE_POWER                 0x30
#define HID_USAGE_MENU                  0x40
#define HID_USAGE_VOLUME_UP             0xe9
#define HID_USAGE_VOLUME_DOWN           0xea
#define DIGITIZER_HAND                  3
#define DIGITIZER_RANGE                 0x1
#define DIGITIZER_TOUCH                 0x2
#define DIGITIZER_POSITION              0x4
#define DIGITIZER_FROM_EDGE_TIP         0x800
#define FIELD_IS_BUILT_IN               0x4
#define FIELD_DIGITIZER_DISPLAY_INTEGRATED 0xb0019
#define MAX_FINGERS                     10

/* A finger that lands this close to an edge is marked as having come in over it; UIKit's
 * edge recognizers (the swipe up that leaves an application, the swipe back) take no touch
 * that is not so marked. Fractions of the screen, as the reference port has them. */
#define EDGE_SIDE       (16.0 / 375)
#define EDGE_TOP        (16.0 / 812)
#define EDGE_BOTTOM     (34.0 / 812)

/* The lines go to the unified log, which is what the port's loader log shows. Not to stderr:
 * backboardd's fd 2 is the kernel console, and a write there can block the calling thread. */
static os_log_t log_handle;

static void
say(const char *format, ...)
{
	char line[256];
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = (int)sizeof(line) - 1;
	}
	if (n > 0) {
		if (log_handle == NULL) {
			log_handle = os_log_create("annibale", "input");
		}
		os_log_with_type(log_handle, OS_LOG_TYPE_DEFAULT, "%{public}s", line);
	}
}

static bool
symbol(void *where, void **slot, const char *name)
{
	*slot = dlsym(where, name);
	if (*slot == NULL) {
		say("annibale: input: %s is not in IOKit; no touch screen\n", name);
		return false;
	}
	return true;
}

static bool
resolve_hid(void)
{
	void *handle = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL);
	void *where = handle != NULL ? handle : RTLD_DEFAULT;

	return symbol(where, (void **)&hid_client_create, "IOHIDEventSystemClientCreateWithType") &&
	    symbol(where, (void **)&hid_client_schedule, "IOHIDEventSystemClientScheduleWithDispatchQueue") &&
	    symbol(where, (void **)&hid_virtual_create, "IOHIDVirtualServiceClientCreateWithCallbacks") &&
	    symbol(where, (void **)&hid_virtual_remove, "IOHIDVirtualServiceClientRemove") &&
	    symbol(where, (void **)&hid_virtual_dispatch, "IOHIDVirtualServiceClientDispatchEvent") &&
	    symbol(where, (void **)&hid_event_digitizer, "IOHIDEventCreateDigitizerEvent") &&
	    symbol(where, (void **)&hid_event_finger, "IOHIDEventCreateDigitizerFingerEvent") &&
	    symbol(where, (void **)&hid_event_keyboard, "IOHIDEventCreateKeyboardEvent") &&
	    symbol(where, (void **)&hid_event_append, "IOHIDEventAppendEvent") &&
	    symbol(where, (void **)&hid_event_set_int, "IOHIDEventSetIntegerValue");
}

static struct {
	bool touching, edge;
	double x, y;
} fingers[MAX_FINGERS];

static CFNumberRef
number(int value)
{
	return CFNumberCreate(NULL, kCFNumberIntType, &value);
}

struct service {
	CFMutableDictionaryRef properties;
	volatile bool opened;
};

static CFTypeRef
service_copy_property(__unused void *target, void *refcon, __unused IOHIDServiceClientRef service, CFStringRef key)
{
	CFTypeRef value = CFDictionaryGetValue(((struct service *)refcon)->properties, key);

	return value ? CFRetain(value) : NULL;
}

static volatile int touch_mode;

static Boolean
service_set_property(__unused void *target, void *refcon, __unused IOHIDServiceClientRef service, CFStringRef key,
    CFTypeRef value)
{
	if (key != NULL && value != NULL && CFEqual(key, CFSTR("DeviceOpenedByEventSystem")) &&
	    CFGetTypeID(value) == CFBooleanGetTypeID() && CFBooleanGetValue(value)) {
		((struct service *)refcon)->opened = true;
	}
	if (key != NULL && value != NULL && CFEqual(key, CFSTR("TouchDetectionMode")) && CFGetTypeID(value) == CFNumberGetTypeID()) {
		int mode = 0;

		CFNumberGetValue(value, kCFNumberIntType, &mode);
		touch_mode = mode;
	}
	return true;
}

static void
service_notification(__unused void *target, __unused void *refcon, __unused IOHIDServiceClientRef service,
    __unused uint32_t type, __unused CFDictionaryRef property)
{
}

static const struct virtual_service_callbacks service_callbacks = {
	.version = 2, .notification = service_notification, .setProperty = service_set_property,
	.copyProperty = service_copy_property,
};

/*
 * The event server is this very program and it is still starting; a service made at the wrong
 * moment is never opened, and backboardd then waits for a digitizer that never comes. Make it
 * again until the server has opened it.
 */
static IOHIDServiceClientRef
make_service(IOHIDEventSystemClientRef client, const char *product, int page, int usage, bool display)
{
	struct service *made = calloc(1, sizeof(*made));
	IOHIDServiceClientRef service = NULL;
	CFMutableDictionaryRef properties = NULL, pair = NULL;
	CFStringRef name = NULL;
	CFNumberRef page_number = NULL, usage_number = NULL, zero = NULL;
	CFArrayRef pairs;

	if (made == NULL) {
		return NULL;
	}
	properties = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	pair = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	name = CFStringCreateWithCString(NULL, product, kCFStringEncodingUTF8);
	page_number = number(page);
	usage_number = number(usage);
	zero = number(0);
	if (properties == NULL || pair == NULL || name == NULL || page_number == NULL || usage_number == NULL || zero == NULL) {
		goto out;
	}
	CFDictionarySetValue(pair, CFSTR("DeviceUsagePage"), page_number);
	CFDictionarySetValue(pair, CFSTR("DeviceUsage"), usage_number);
	pairs = CFArrayCreate(NULL, (const void **)&pair, 1, &kCFTypeArrayCallBacks);
	if (pairs == NULL) {
		goto out;
	}
	CFDictionarySetValue(properties, CFSTR("PrimaryUsagePage"), page_number);
	CFDictionarySetValue(properties, CFSTR("PrimaryUsage"), usage_number);
	CFDictionarySetValue(properties, CFSTR("DeviceUsagePage"), page_number);
	CFDictionarySetValue(properties, CFSTR("DeviceUsage"), usage_number);
	CFDictionarySetValue(properties, CFSTR("DeviceUsagePairs"), pairs);
	CFDictionarySetValue(properties, CFSTR("Built-In"), kCFBooleanTrue);
	CFDictionarySetValue(properties, CFSTR("Transport"), CFSTR("SPI"));
	CFDictionarySetValue(properties, CFSTR("Manufacturer"), CFSTR("annibale"));
	CFDictionarySetValue(properties, CFSTR("Product"), name);
	CFDictionarySetValue(properties, CFSTR("VendorID"), zero);
	CFDictionarySetValue(properties, CFSTR("ProductID"), zero);
	if (display) {
		CFDictionarySetValue(properties, CFSTR("DisplayIntegrated"), kCFBooleanTrue);
	}
	CFRelease(pairs);
	made->properties = properties;          /* the dictionary stays: service_copy_property() answers from it */
	for (int attempt = 1; attempt <= 20; attempt++) {
		made->opened = false;
		say("annibale: input: virtual create attempt %d\n", attempt);
		service = hid_virtual_create(client, properties, &service_callbacks, NULL, made);
		say("annibale: input: virtual create returned %p\n", (void *)service);
		if (service == NULL) {
			break;
		}
		for (int tenths = 0; tenths < 20 && !made->opened; tenths++) {
			usleep(100000);
		}
		if (made->opened) {
			break;
		}
		say("annibale: input: the event server has not opened \"%s\" (attempt %d): making it again\n", product, attempt);
		hid_virtual_remove(service);
		CFRelease(service);
		service = NULL;
	}
out:
	if (page_number != NULL) {
		CFRelease(page_number);
	}
	if (usage_number != NULL) {
		CFRelease(usage_number);
	}
	if (zero != NULL) {
		CFRelease(zero);
	}
	if (name != NULL) {
		CFRelease(name);
	}
	if (pair != NULL) {
		CFRelease(pair);
	}
	return service;
}

/* One sample: the hand, and under it every finger that is down or has just lifted. */
static void
send_touch(IOHIDServiceClientRef screen, const struct annibale_touch *t)
{
	uint32_t change = t->type == ANNIBALE_TOUCH_MOVE ? DIGITIZER_POSITION : DIGITIZER_RANGE | DIGITIZER_TOUCH;
	IOHIDEventRef hand, finger;
	bool any = false;
	unsigned f = t->finger;

	if (f >= MAX_FINGERS || (t->type != ANNIBALE_TOUCH_DOWN && !fingers[f].touching)) {
		return;
	}
	fingers[f].touching = t->type != ANNIBALE_TOUCH_UP;
	fingers[f].x = t->x / 65535.0;
	fingers[f].y = t->y / 65535.0;
	if (t->type == ANNIBALE_TOUCH_DOWN) {
		fingers[f].edge = fingers[f].x < EDGE_SIDE || fingers[f].x > 1 - EDGE_SIDE || fingers[f].y < EDGE_TOP ||
		    fingers[f].y > 1 - EDGE_BOTTOM;
	}
	for (unsigned i = 0; i < MAX_FINGERS; i++) {
		any |= fingers[i].touching;
	}
	hand = hid_event_digitizer(NULL, t->time, DIGITIZER_HAND, 0, 0, change & ~DIGITIZER_RANGE, 0,
	    fingers[f].x, fingers[f].y, 0, 0, 0, 0, any, any, 0);
	if (hand == NULL) {
		return;
	}
	hid_event_set_int(hand, FIELD_DIGITIZER_DISPLAY_INTEGRATED, 1);
	hid_event_set_int(hand, FIELD_IS_BUILT_IN, 1);
	for (unsigned i = 0; i < MAX_FINGERS; i++) {
		if (!fingers[i].touching && i != f) {
			continue;
		}
		finger = hid_event_finger(NULL, t->time, i + 1, i + 2,
		    (i == f ? change : 0) | (fingers[i].edge ? DIGITIZER_FROM_EDGE_TIP : 0), fingers[i].x, fingers[i].y, 0,
		    fingers[i].touching ? 1.0 : 0.0, 0, fingers[i].touching, fingers[i].touching, 0);
		if (finger != NULL) {
			hid_event_set_int(finger, FIELD_DIGITIZER_DISPLAY_INTEGRATED, 1);
			hid_event_append(hand, finger, 0);
			CFRelease(finger);
		}
	}
	hid_virtual_dispatch(screen, hand);
	CFRelease(hand);
}

static void
send_button(IOHIDServiceClientRef buttons, const struct annibale_touch *t)
{
	uint32_t usage = t->finger == ANNIBALE_BUTTON_LOCK ? HID_USAGE_POWER : t->finger == ANNIBALE_BUTTON_HOME ? HID_USAGE_MENU :
	    t->finger == ANNIBALE_BUTTON_VOLUME_UP ? HID_USAGE_VOLUME_UP : t->finger == ANNIBALE_BUTTON_VOLUME_DOWN ?
	    HID_USAGE_VOLUME_DOWN : 0;
	IOHIDEventRef event;

	if (usage == 0) {
		return;
	}
	event = hid_event_keyboard(NULL, t->time, HID_PAGE_CONSUMER, usage, t->type == ANNIBALE_BUTTON_DOWN, 0);
	if (event == NULL) {
		return;
	}
	hid_event_set_int(event, FIELD_IS_BUILT_IN, 1);
	hid_virtual_dispatch(buttons, event);
	CFRelease(event);
}

/*
 * boot-arg annibale_touch_replay=1|2: post a tap (1) or swipes up from the bottom edge (2)
 * to /dev/annibale-touch once the service is up -- a touch the system can be seen to take
 * without a finger on the panel. The kernel stamps the samples and its driver posts them
 * back; this thread reads them like any other. The posts are made from a thread of their
 * own so the reader here runs at the same time and the events reach the system as posted.
 */
static int
replay_mode(void)
{
	char arguments[1024] = "";
	size_t size = sizeof(arguments) - 1;
	const char *at;

	if (sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) != 0) {
		return 0;
	}
	at = strstr(arguments, "annibale_touch_replay=");
	return at != NULL ? atoi(at + sizeof("annibale_touch_replay=") - 1) : 0;
}

static void *
replay_thread(void *arg)
{
	int device = (int)(intptr_t)arg;
	struct annibale_touch t = { .finger = 0 };
	int mode = replay_mode(), wrote = 0, failed = 0;

#define POST() do { if (write(device, &t, sizeof(t)) == (ssize_t)sizeof(t)) { wrote++; } else { failed++; } } while (0)
	if (mode == 1) {
		usleep(2000000);
		t.time = mach_absolute_time();
		t.type = ANNIBALE_TOUCH_DOWN;
		t.x = 32768;
		t.y = 32768;
		POST();
		usleep(80000);
		t.type = ANNIBALE_TOUCH_UP;
		POST();
	} else if (mode == 2) {
		/*
		 * The touch service exists seconds before SpringBoard can take touches: run198
		 * (service 16:03:00.8, SpringBoard's HID connection 16:03:11.8, its touch stream
		 * 16:03:13.9, lock screen presented 16:03:16.7, idle sleep 16:03:26.4). A single
		 * swipe 2 s after the service is dropped ("no client connection"). Swipe from the
		 * bottom edge again and again over that window; a swipe on the home screen after
		 * the unlock does nothing.
		 */
		for (int round = 0; round < 9; round++) {
			usleep(round == 0 ? 13000000 : 1500000);
			t.time = mach_absolute_time();
			t.type = ANNIBALE_TOUCH_DOWN;
			t.x = 32768;
			t.y = 64000;
			POST();
			for (int i = 1; i <= 12; i++) {
				t.type = ANNIBALE_TOUCH_MOVE;
				t.y = (uint32_t)(64000 - (64000 - 26000) * i / 12);
				POST();
				usleep(12000);
			}
			t.type = ANNIBALE_TOUCH_UP;
			POST();
			say("annibale: input: replay 2 round %d posted: %d written, %d failed\n", round, wrote, failed);
		}
	}
#undef POST
	return NULL;
}

static void *
input_thread(__unused void *arg)
{
	static const int types[] = { HID_CLIENT_SIMPLE, HID_CLIENT_RATE_CONTROLLED };
	IOHIDEventSystemClientRef client = NULL;
	IOHIDServiceClientRef screen = NULL, buttons = NULL;
	struct annibale_touch t;
	unsigned count = 0;
	int device;

	pthread_setname_np("annibale input");
	say("annibale: input: the input thread runs\n");
	if (!resolve_hid()) {
		return NULL;
	}
	say("annibale: input: the HID symbols are resolved\n");
	device = open(ANNIBALE_TOUCH_DEVICE, O_RDWR);
	if (device < 0) {
		say("annibale: input: %s: %s\n", ANNIBALE_TOUCH_DEVICE, strerror(errno));
		return NULL;
	}
	say("annibale: input: %s is open\n", ANNIBALE_TOUCH_DEVICE);
	say("annibale: input: making the HID client now\n");
	for (unsigned i = 0; screen == NULL && i < sizeof(types) / sizeof(types[0]); i++) {
		say("annibale: input: making a HID client of type %d\n", types[i]);
		client = hid_client_create(NULL, types[i], NULL);
		say("annibale: input: HID client of type %d: %p\n", types[i], (void *)client);
		if (client == NULL) {
			continue;
		}
		hid_client_schedule(client, dispatch_queue_create("annibale.input", NULL));
		say("annibale: input: the HID client of type %d is scheduled\n", types[i]);
		screen = make_service(client, "Annibale touch screen", HID_PAGE_DIGITIZER, HID_USAGE_TOUCH_SCREEN, true);
		if (screen == NULL) {
			say("annibale: input: a HID client of type %d may not create services\n", types[i]);
		}
	}
	if (screen != NULL) {
		buttons = make_service(client, "Annibale buttons", HID_PAGE_CONSUMER, HID_USAGE_CONSUMER_CONTROL, false);
	}
	say("annibale: input: touch screen service %p, buttons %p\n", (void *)screen, (void *)buttons);
	if (screen == NULL) {
		return NULL;
	}
	if (replay_mode() != 0) {
		pthread_t replay;

		if (pthread_create(&replay, NULL, replay_thread, (void *)(intptr_t)device) == 0) {
			pthread_detach(replay);
		} else {
			say("annibale: input: no replay thread\n");
		}
	}
	while (read(device, &t, sizeof(t)) == (ssize_t)sizeof(t)) {
		if (count++ < 4) {
			say("annibale: input: sample type %u finger %u at %u %u\n", t.type, t.finger, t.x, t.y);
		}
		if (t.type > ANNIBALE_TOUCH_UP) {
			if (buttons != NULL) {
				send_button(buttons, &t);
			}
		} else {
			send_touch(screen, &t);
		}
	}
	say("annibale: input: %s: %s\n", ANNIBALE_TOUCH_DEVICE, strerror(errno));
	return NULL;
}

__attribute__((constructor))
static void
annibale_touch_init(void)
{
	const char *name = getprogname();
	pthread_t thread;

	if (name == NULL || strcmp(name, "backboardd") != 0) {
		return;
	}
	say("annibale: input: the library is in backboardd\n");
	if (pthread_create(&thread, NULL, input_thread, NULL) == 0) {
		pthread_detach(thread);
	} else {
		say("annibale: input: no thread\n");
	}
}
