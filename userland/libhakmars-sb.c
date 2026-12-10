/* libhakmars-sb.dylib: swizzle SpringBoard's activation/setup gates.
 * Address-free: classes and ivars are found by name at load time. */
typedef unsigned long usize;
typedef void *SEL;
typedef void (*IMP)(void);
typedef struct objc_class *Class;
typedef struct objc_method *Method;
typedef struct objc_ivar *Ivar;

extern Class objc_getClass(const char *);
extern SEL sel_registerName(const char *);
extern Method class_getInstanceMethod(Class, SEL);
extern Method *class_copyMethodList(Class, unsigned *);
extern Ivar *class_copyIvarList(Class, unsigned *);
extern IMP method_getImplementation(Method);
extern IMP method_setImplementation(Method, IMP);
extern const char *method_getTypeEncoding(Method);
extern SEL method_getName(Method);
extern const char *sel_getName(SEL);
extern const char *ivar_getName(Ivar);
extern long ivar_getOffset(Ivar);
extern void free(void *);
extern int open(const char *, int, ...);
extern long write(int, const void *, usize);
extern int snprintf(char *, usize, const char *, ...);
extern int vsnprintf(char *, usize, const char *, __builtin_va_list);
extern void _dyld_register_func_for_add_image(void (*)(const void *, long));

static int con = -1;
static void say(const char *f, ...)
{
	char b[640];
	__builtin_va_list ap;
	int n;
	__builtin_va_start(ap, f);
	n = vsnprintf(b, sizeof(b), f, ap);
	__builtin_va_end(ap);
	if (n > 0) {
		if (con < 0) con = open("/dev/console", 1);
		if (con >= 0) write(con, b, (usize)n);
		write(2, b, (usize)n);
	}
}

static int low_has(const char *s, const char *pat)
{
	usize i, j;
	if (!s) return 0;
	for (i = 0; s[i]; i++) {
		for (j = 0; pat[j]; j++) {
			char c = s[i + j];
			if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
			if (c != pat[j]) break;
		}
		if (!pat[j]) return 1;
	}
	return 0;
}

static long activation_off = -1;
static IMP orig_setup;
static IMP orig_reason;
static int did_setup, did_reason;

static void setup_activation(void *self, void *_cmd)
{
	if (activation_off >= 0) {
		*(int *)((char *)self + activation_off) = 2;
		say("hakmars-sb: activation state = 2 at +0x%lx (self %p)\n", activation_off, self);
	} else {
		say("hakmars-sb: no activation ivar; calling original\n");
		if (orig_setup) ((void (*)(void *, void *))orig_setup)(self, _cmd);
	}
}

static void set_reason(void *self, void *_cmd, long reason)
{
	if (orig_reason) ((void (*)(void *, void *, long))orig_reason)(self, _cmd, 0);
	say("hakmars-sb: setup required reason %ld forced to 0\n", reason);
}

static void find_ivar(Class c)
{
	unsigned n = 0, i;
	Ivar *ivs;

	ivs = class_copyIvarList(c, &n);
	for (i = 0; i < n; i++) {
		const char *name = ivar_getName(ivs[i]);
		long off = ivar_getOffset(ivs[i]);
		say("hakmars-sb: SBLockdownManager ivar %s +0x%lx\n", name ? name : "?", off);
		if (name && low_has(name, "activationstate")) activation_off = off;
	}
	if (activation_off < 0) {
		for (i = 0; i < n; i++) {
			const char *name = ivar_getName(ivs[i]);
			if (name && low_has(name, "activation")) { activation_off = ivar_getOffset(ivs[i]); break; }
		}
	}
	if (ivs) free(ivs);
}

static void list_activation_methods(Class c)
{
	unsigned n = 0, i;
	Method *ms = class_copyMethodList(c, &n);

	for (i = 0; i < n; i++) {
		const char *sn = sel_getName(method_getName(ms[i]));
		if (low_has(sn, "activation") || low_has(sn, "setuprequired") || low_has(sn, "setupdone")) {
			say("hakmars-sb: method %s %s\n", sn, method_getTypeEncoding(ms[i]) ? method_getTypeEncoding(ms[i]) : "?");
		}
	}
	if (ms) free(ms);
}

static void try_swizzle(void)
{
	Class c, s;
	Method m;

	if (!did_setup) {
		c = objc_getClass("SBLockdownManager");
		if (c) {
			find_ivar(c);
			list_activation_methods(c);
			m = class_getInstanceMethod(c, sel_registerName("_setupActivationState"));
			if (m) {
				orig_setup = method_getImplementation(m);
				method_setImplementation(m, (IMP)setup_activation);
				did_setup = 1;
				say("hakmars-sb: swizzled -[SBLockdownManager _setupActivationState] type %s\n",
				    method_getTypeEncoding(m) ? method_getTypeEncoding(m) : "?");
			} else {
				say("hakmars-sb: no _setupActivationState on SBLockdownManager\n");
			}
		}
	}
	if (!did_reason) {
		s = objc_getClass("SBSetupManager");
		if (s) {
			m = class_getInstanceMethod(s, sel_registerName("_setSetupRequiredReason:"));
			if (m) {
				orig_reason = method_getImplementation(m);
				method_setImplementation(m, (IMP)set_reason);
				did_reason = 1;
				say("hakmars-sb: swizzled -[SBSetupManager _setSetupRequiredReason:] type %s\n",
				    method_getTypeEncoding(m) ? method_getTypeEncoding(m) : "?");
			} else {
				list_activation_methods(s);
				say("hakmars-sb: no _setSetupRequiredReason: on SBSetupManager\n");
			}
		}
	}
}

static void image_added(const void *hdr, long vmaddr)
{
	(void)hdr; (void)vmaddr;
	if (!(did_setup && did_reason)) try_swizzle();
}

__attribute__((constructor)) static void init(void)
{
	say("hakmars-sb: inserted; swizzling activation/setup gates\n");
	try_swizzle();
	if (!(did_setup && did_reason)) {
		_dyld_register_func_for_add_image(image_added);
		say("hakmars-sb: will retry as images are added (setup=%d reason=%d)\n", did_setup, did_reason);
	}
}
