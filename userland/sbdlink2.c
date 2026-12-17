/*
 * sbdlink: SpringBoard helpers carried by DYLD_INSERT_LIBRARIES, for the mars port.
 *
 * Environment word SBDLINK (comma separated, set through kern.annibale.env):
 *   dlmax   CADisplayLinks made for UIKit's in-process animation manager run at the
 *           panel's rate (the K90 inject_sb26_rate.c mechanism).
 *   dllog   log every display link made and every rate asked of it.
 *   stall   sample the main thread's stack when a run-loop turn exceeds 25 ms and write
 *           "tl: t <ms> <image+offset>..." lines through kern.annibale.say.
 *   rates   report UIScreen/CADisplay rates at 5 and 30 seconds.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <objc/runtime.h>
#include <objc/message.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <ptrauth.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

static int
env_has(const char *env, const char *token)
{
    size_t n;

    if (env == NULL) {
        return 0;
    }
    n = strlen(token);
    for (const char *at = strstr(env, token); at; at = strstr(at + 1, token)) {
        if ((at == env || at[-1] == ',') && (at[n] == ',' || at[n] == 0)) {
            return 1;
        }
    }
    return 0;
}

/* ---- screen rate report ------------------------------------------------------------------------ */

static void
print_screen_rates(const char *when)
{
    Class screen_class = objc_getClass("UIScreen"), display_class = objc_getClass("CADisplay");
    SEL main_screen = sel_registerName("mainScreen"), main_display = sel_registerName("mainDisplay");
    SEL maximum = sel_registerName("maximumFramesPerSecond"), current_mode = sel_registerName("currentMode");
    SEL refresh_rate = sel_registerName("refreshRate");
    long screen_max = -1, display_max = -1;
    double display_rate = -1, mode_rate = -1;
    id screen = screen_class && class_getClassMethod(screen_class, main_screen) ?
        ((id (*)(Class, SEL))objc_msgSend)(screen_class, main_screen) : nil;
    if (screen && class_getInstanceMethod(object_getClass(screen), maximum)) {
        screen_max = ((long (*)(id, SEL))objc_msgSend)(screen, maximum);
    }
    id display = display_class && class_getClassMethod(display_class, main_display) ?
        ((id (*)(Class, SEL))objc_msgSend)(display_class, main_display) : nil;
    if (display && class_getInstanceMethod(object_getClass(display), maximum)) {
        display_max = ((long (*)(id, SEL))objc_msgSend)(display, maximum);
    }
    if (display && class_getInstanceMethod(object_getClass(display), refresh_rate)) {
        display_rate = ((double (*)(id, SEL))objc_msgSend)(display, refresh_rate);
    }
    id mode = display && class_getInstanceMethod(object_getClass(display), current_mode) ?
        ((id (*)(id, SEL))objc_msgSend)(display, current_mode) : nil;
    if (mode && class_getInstanceMethod(object_getClass(mode), refresh_rate)) {
        mode_rate = ((double (*)(id, SEL))objc_msgSend)(mode, refresh_rate);
    }
    fprintf(stderr, "sbdlink: rate %s: UIScreen.maximumFramesPerSecond=%ld CADisplay.maximumFramesPerSecond=%ld "
        "refreshRate=%g currentMode.refreshRate=%g\n", when, screen_max, display_max, display_rate, mode_rate);
    fflush(stderr);
}

static void
rates_later(void *context)
{
    print_screen_rates((const char *)context);
}

/* ---- display links ----------------------------------------------------------------------------- */

typedef struct {
    float minimum, maximum, preferred;
} frame_rate_range;

static const char *const dl_full_for[] = { "UIViewInProcessAnimationManager", "UIKit.InProcessAnimationManager" };
#define DL_LOG_MAX 300

static id (*original_with_target)(id, SEL, id, SEL);
static id (*original_with_display)(id, SEL, id, id, SEL);
static void (*original_set_fps)(id, SEL, long);
static void (*original_set_range)(id, SEL, frame_rate_range);
static int dl_max, dl_log;
static atomic_uint dl_logged;
static char dl_full_key;
static mach_timebase_info_data_t dl_timebase;

static unsigned long long
dl_micros(void)
{
    if (dl_timebase.denom == 0) {
        mach_timebase_info(&dl_timebase);
    }
    return (unsigned long long)((mach_absolute_time() * dl_timebase.numer / dl_timebase.denom) / 1000);
}

static int
full_rate(id link)
{
    return dl_max && objc_getAssociatedObject(link, &dl_full_key) != nil;
}

static int
log_slot(void)
{
    return dl_log && atomic_fetch_add_explicit(&dl_logged, 1, memory_order_relaxed) < DL_LOG_MAX;
}

static const char *
caller(const void *address, char *buffer, size_t size)
{
    Dl_info info;

    if (!dladdr(address, &info) || !info.dli_fname) {
        snprintf(buffer, size, "%p", address);
        return buffer;
    }
    const char *image = strrchr(info.dli_fname, '/') ? strrchr(info.dli_fname, '/') + 1 : info.dli_fname;
    snprintf(buffer, size, "%s+%#lx", image, (unsigned long)((uintptr_t)address - (uintptr_t)info.dli_fbase));
    return buffer;
}

static void
made(id link, id target, SEL action, const void *from)
{
    char who[256];

    for (size_t i = 0; link && target && i < sizeof(dl_full_for) / sizeof(dl_full_for[0]); i++) {
        if (!strcmp(object_getClassName(target), dl_full_for[i])) {
            objc_setAssociatedObject(link, &dl_full_key, (id)kCFBooleanTrue, OBJC_ASSOCIATION_ASSIGN);
        }
    }
    if (log_slot()) {
        fprintf(stderr, "sbdlink: display link %p made for -[%s %s] by %s at %llu\n", (void *)link,
            target ? object_getClassName(target) : "nil", action ? sel_getName(action) : "",
            caller(from, who, sizeof(who)), dl_micros());
        fflush(stderr);
    }
}

static id
with_target(id self, SEL selector, id target, SEL action)
{
    id link = original_with_target(self, selector, target, action);

    made(link, target, action, __builtin_return_address(0));
    return link;
}

static id
with_display(id self, SEL selector, id display, id target, SEL action)
{
    id link = original_with_display(self, selector, display, target, action);

    made(link, target, action, __builtin_return_address(0));
    return link;
}

static void
set_fps(id self, SEL selector, long fps)
{
    char who[256];
    int full = full_rate(self);

    if (log_slot()) {
        fprintf(stderr, "sbdlink: display link %p asked for %ld a second%s by %s at %llu\n", (void *)self, fps,
            full ? " (dropped)" : "", caller(__builtin_return_address(0), who, sizeof(who)), dl_micros());
        fflush(stderr);
    }
    original_set_fps(self, selector, full ? 0 : fps);
}

static void
set_range(id self, SEL selector, frame_rate_range range)
{
    char who[256];
    int full = full_rate(self);

    if (log_slot()) {
        fprintf(stderr, "sbdlink: display link %p asked for %.0f..%.0f, %.0f a second%s by %s at %llu\n", (void *)self,
            range.minimum, range.maximum, range.preferred, full ? " (dropped)" : "",
            caller(__builtin_return_address(0), who, sizeof(who)), dl_micros());
        fflush(stderr);
    }
    if (full) {
        range = (frame_rate_range){ 0, 0, 0 };
    }
    original_set_range(self, selector, range);
}

static IMP
replace(Class cls, int class_method, const char *name, const char *encoding, IMP with)
{
    SEL selector = sel_registerName(name);
    Method method = class_method ? class_getClassMethod(cls, selector) : class_getInstanceMethod(cls, selector);
    const char *found = method ? method_getTypeEncoding(method) : NULL;

    if (!found || strcmp(found, encoding)) {
        fprintf(stderr, "sbdlink: display link %s not replaced (encoding %s)\n", name, found ? found : "missing");
        return NULL;
    }
    return method_setImplementation(method, with);
}

static void
install_display_links(void)
{
    Class link = objc_getClass("CADisplayLink");

    if (!link) {
        fprintf(stderr, "sbdlink: CADisplayLink class missing\n");
        return;
    }
    original_with_target = (id (*)(id, SEL, id, SEL))replace(link, 1, "displayLinkWithTarget:selector:",
        "@32@0:8@16:24", (IMP)with_target);
    original_with_display = (id (*)(id, SEL, id, id, SEL))replace(link, 1, "displayLinkWithDisplay:target:selector:",
        "@40@0:8@16@24:32", (IMP)with_display);
    original_set_fps = (void (*)(id, SEL, long))replace(link, 0, "setPreferredFramesPerSecond:", "v24@0:8q16",
        (IMP)set_fps);
    original_set_range = (void (*)(id, SEL, frame_rate_range))replace(link, 0, "setPreferredFrameRateRange:",
        "v28@0:8{CAFrameRateRange=fff}16", (IMP)set_range);
    fprintf(stderr, "sbdlink: display links: made %d/%d, fps %d, range %d%s%s\n", original_with_target != NULL,
        original_with_display != NULL, original_set_fps != NULL, original_set_range != NULL,
        dl_max ? "; in-process animation manager at the panel rate" : "",
        dl_log ? "; logged" : "");
    fflush(stderr);
}

/* ---- main-thread run-loop stall sampler -------------------------------------------------------- */

static volatile uint64_t turn_began;
static uintptr_t main_stack_top, main_stack_bottom;
static mach_timebase_info_data_t timebase;

static void __attribute__((format(printf, 1, 2)))
say(const char *format, ...)
{
    char line[1024];
    va_list args;

    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    sysctlbyname("kern.annibale.say", NULL, NULL, line, strlen(line) + 1);
}

static void
stall_say(mach_port_t thread, uint64_t ms)
{
    arm_thread_state64_t state;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    uintptr_t pcs[14];
    unsigned depth = 0, i;
    char line[1024];
    int at;

    if (thread_suspend(thread) != KERN_SUCCESS) {
        return;
    }
    if (thread_get_state(thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) == KERN_SUCCESS) {
        uintptr_t pc = (uintptr_t)arm_thread_state64_get_pc(state);
        uintptr_t fp = (uintptr_t)arm_thread_state64_get_fp(state);

        pcs[depth++] = (uintptr_t)ptrauth_strip((void *)pc, ptrauth_key_return_address);
        while (depth < sizeof(pcs) / sizeof(pcs[0]) &&
               fp >= main_stack_bottom && fp + 16 <= main_stack_top && (fp & 15) == 0) {
            uintptr_t next = ((uintptr_t *)fp)[0];
            uintptr_t lr = ((uintptr_t *)fp)[1];

            if (lr == 0) {
                break;
            }
            pcs[depth++] = (uintptr_t)ptrauth_strip((void *)lr, ptrauth_key_return_address);
            if (next <= fp) {
                break;
            }
            fp = next;
        }
    }
    thread_resume(thread);
    at = snprintf(line, sizeof(line), "tl: t %llu", (unsigned long long)ms);
    for (i = 0; i < depth && at < (int)sizeof(line) - 96; i++) {
        Dl_info info;

        if (dladdr((void *)pcs[i], &info) != 0 && info.dli_fname != NULL) {
            const char *image = strrchr(info.dli_fname, '/');

            at += snprintf(line + at, sizeof(line) - at, " %s+%#lx",
                image != NULL ? image + 1 : info.dli_fname, pcs[i] - (uintptr_t)info.dli_fbase);
            if (at < (int)sizeof(line) && info.dli_sname != NULL &&
                strcmp(info.dli_sname, "<redacted>") != 0 &&
                pcs[i] - (uintptr_t)info.dli_saddr < 0x4000) {
                at += snprintf(line + at, sizeof(line) - at, "(%s+%#lx)", info.dli_sname,
                    pcs[i] - (uintptr_t)info.dli_saddr);
            }
        } else {
            at += snprintf(line + at, sizeof(line) - at, " %#lx", pcs[i]);
        }
    }
    say("%s\n", line);
}

static void *
stall_watch(void *argument)
{
    mach_port_t main_thread = (mach_port_t)(uintptr_t)argument;
    uint64_t said_turn = 0, next_ms = 25;

    for (;;) {
        usleep(5000);
        uint64_t began = turn_began;
        if (began == 0) {
            continue;
        }
        uint64_t ms = (mach_absolute_time() - began) * timebase.numer / timebase.denom / 1000000;

        if (began != said_turn) {
            said_turn = began;
            next_ms = 25;
        }
        if (ms >= next_ms && ms < 2000) {
            stall_say(main_thread, ms);
            next_ms = ms + 15;
        }
    }
    return NULL;
}

static void
main_loop_turn(__unused CFRunLoopObserverRef observer, CFRunLoopActivity activity, __unused void *info)
{
    if (activity & (kCFRunLoopBeforeSources | kCFRunLoopAfterWaiting)) {
        if (turn_began == 0) {
            turn_began = mach_absolute_time();
        }
    } else if (activity & (kCFRunLoopBeforeWaiting | kCFRunLoopExit)) {
        turn_began = 0;
    }
}

static void
watch_main_loop(void)
{
    mach_timebase_info(&timebase);
    main_stack_top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    main_stack_bottom = main_stack_top - pthread_get_stacksize_np(pthread_self());

    pthread_t watcher;
    if (pthread_create(&watcher, NULL, stall_watch, (void *)(uintptr_t)mach_thread_self()) == 0) {
        pthread_detach(watcher);
    }
    CFRunLoopObserverRef obs = CFRunLoopObserverCreate(NULL,
        kCFRunLoopBeforeSources | kCFRunLoopAfterWaiting | kCFRunLoopBeforeWaiting | kCFRunLoopExit,
        true, 0, main_loop_turn, NULL);
    if (obs != NULL) {
        CFRunLoopAddObserver(CFRunLoopGetMain(), obs, kCFRunLoopCommonModes);
        CFRelease(obs);
    }
    fprintf(stderr, "sbdlink: stall_watch: main loop observer installed\n");
    fflush(stderr);
}

/* Options from /private/var/tmp/sbdlink.cfg (comma separated words). */
static char
read_cfg(char *buffer, size_t size)
{
    int fd = open("/private/var/tmp/sbdlink.cfg", O_RDONLY);
    size_t n = 0;

    if (fd < 0) {
        return 0;
    }
    while (n + 1 < size) {
        ssize_t got = read(fd, buffer + n, size - 1 - n);
        if (got <= 0) {
            break;
        }
        n += (size_t)got;
    }
    close(fd);
    while (n > 0 && (buffer[n - 1] == '\n' || buffer[n - 1] == '\r' || buffer[n - 1] == ' ')) {
        n--;
    }
    buffer[n] = 0;
    return 1;
}

__attribute__((constructor)) static void
sbdlink_init(void)
{
    const char *env = getenv("SBDLINK");
    char cfg[256] = "";
    char words[512];

    read_cfg(cfg, sizeof(cfg));
    snprintf(words, sizeof(words), "%s%s%s", env ? env : "", env && cfg[0] ? "," : "", cfg);
    fprintf(stderr, "sbdlink: loaded env=%s cfg=%s\n", env ? env : "(null)", cfg[0] ? cfg : "-");
    fflush(stderr);
    dl_max = env_has(words, "dlmax");
    dl_log = env_has(words, "dllog");
    if (dl_max || dl_log) {
        install_display_links();
    }
    if (env_has(words, "stall")) {
        watch_main_loop();
    }
    if (env_has(words, "rates")) {
        dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(),
            (void *)"5s", rates_later);
        dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), dispatch_get_main_queue(),
            (void *)"30s", rates_later);
    }
}
