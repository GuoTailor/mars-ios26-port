/*
 * Frame information for the window server (native IOMobileFramebuffer contract: selectors 74, 73 and
 * notification type 3, as MiniFramebufferFrameInfo.inc in the K90 port): when each swap reached the
 * panel. iOS 26's QuartzCore (23G90) asks which fields the display reports (selector 74), subscribes to
 * notification type 3 and turns fields on (selector 73). Its frame_info_callback puts
 * Presentation_time into the display's shared timing page (the heartbeat and every CADisplayLink take
 * their phase and period from it) and recycles the surface of every swap reported done.
 *
 * Times are reported in continuous time; the framework converts to absolute time. The presented time of
 * a swap is the panel readout that took it (the scan model gPanel in MiniIOMobileFramebuffer.cpp, or
 * when that is not available the time the latch was seen), less fb_frameinfo_lead_us (default 5000),
 * never in the future.
 *
 * Included by MiniIOMobileFramebuffer.cpp after both of its classes.
 */
#define FRAME_INFO_LEAD_MAX_US  8000
#define FRAME_INFO_HELD_MAX     3       /* refreshes a swap is held back for at most */

/*
 * fb_frameinfo=0 offers no fields (CA keeps its fallback presentation path). fb_frameinfo_lead_us: how far
 * before the panel's readout the time reported to CoreAnimation lies.
 */
static uint32_t gFrameInfo = 1, gFrameInfoLeadUs = 5000;
static uint64_t gFrameInfoSent, gFrameInfoUnsent;

void
IOMobileFramebuffer::frameInfoStart(void)
{
	bzero(fFrameInfo, sizeof(fFrameInfo));
	bzero(fFrameInfoClients, sizeof(fFrameInfoClients));
	fFrameInfoLock = IOLockAlloc();
	PE_parse_boot_argn("fb_frameinfo", &gFrameInfo, sizeof(gFrameInfo));
	PE_parse_boot_argn("fb_frameinfo_lead_us", &gFrameInfoLeadUs, sizeof(gFrameInfoLeadUs));
	if (gFrameInfoLeadUs > FRAME_INFO_LEAD_MAX_US) {
		gFrameInfoLeadUs = FRAME_INFO_LEAD_MAX_US;
	}
	fFrameInfoOffered = gFrameInfo != 0 && fFrameInfoLock != NULL;
	if (fFrameInfoOffered) {
		IOLog("MiniIOMobileFramebuffer: frame info: %u fields, lead %u us, panel scan %s\n",
		    (unsigned) kFBFrameInfoTags, gFrameInfoLeadUs, gPanel.ok ? "known" : "unknown");
	}
}

/* The next panel readout after now (0 while the scan model is not available). */
static uint64_t
frameInfoNextReadout(void)
{
	if (!gPanel.ok || gPanel.period == 0) {
		return 0;
	}
	scanObserve();
	if (!gPanel.ok) {
		return 0;
	}
	return scanNextStart(mach_absolute_time());
}

/* A client wants the notifications (or, wanted false, is going away: none is sent to it after this returns). */
IOReturn
IOMobileFramebuffer::frameInfoClient(IOMobileFramebufferUserClient * client, bool wanted)
{
	IOReturn result = wanted ? kIOReturnNoResources : kIOReturnSuccess;

	if (!fFrameInfoOffered) {
		return kIOReturnSuccess;
	}
	IOLockLock(fFrameInfoLock);
	for (unsigned i = 0; i < FRAME_INFO_CLIENTS; i++) {
		if (fFrameInfoClients[i] == client) {
			fFrameInfoClients[i] = NULL;
		}
		if (wanted && result != kIOReturnSuccess && fFrameInfoClients[i] == NULL) {
			fFrameInfoClients[i] = client;
			result = kIOReturnSuccess;
		}
	}
	IOLockUnlock(fFrameInfoLock);
	IOLog("MiniIOMobileFramebuffer: frame info client %s -> %#x (offered %d)\n", wanted ? "on" : "off", result, fFrameInfoOffered);
	return result;
}

/* SwapEnd: when the client meant SWAP to be seen (23G90's request begins with the requested presentation time; 0: not given). */
void
IOMobileFramebuffer::frameInfoRequested(uint32_t swap, uint64_t requested)
{
	struct FrameInfo * info = &fFrameInfo[swap % FRAME_INFO_SWAPS];

	if (!fFrameInfoOffered) {
		return;
	}
	IOLockLock(fFrameInfoLock);
	info->swap = swap;
	info->requested = requested;
	info->ready = info->taken = 0;
	IOLockUnlock(fFrameInfoLock);
	{
		static uint32_t said;
		uint64_t now = mach_absolute_time();
		uint64_t nowCont = absolutetime_to_continuoustime(now);

		if (said++ < 8) {
			IOLog("MiniIOMobileFramebuffer: frame info requested swap %u requested %llu nowCont %llu diff %lld taken0 %llu\n",
			    swap, requested, nowCont, (int64_t) (requested - nowCont), info->taken);
		}
	}
}

/*
 * SWAP is ready for the panel. With surfaces to spare the window server draws ahead and says when it means the
 * swap to be seen; one that is done early waits here for its turn, as in the K90 port (§5 of its display clock
 * notes: shown at once it would be a refresh ahead of its place and the pipeline depth would switch back and
 * forth). The times asked for are on the clock frameInfoDone() reports, the panel's less the lead.
 */
void
IOMobileFramebuffer::frameInfoHold(uint32_t swap, uint64_t * target)
{
	struct FrameInfo * info = &fFrameInfo[swap % FRAME_INFO_SWAPS];
	uint64_t now, next, wanted, lead, period, until = 0, requested;

	if (!fFrameInfoOffered || gFrameInfo == 0 || !gPanel.ok || gPanel.period == 0) {
		return;
	}
	IOLockLock(fFrameInfoLock);
	requested = info->swap == swap ? info->requested : 0;
	IOLockUnlock(fFrameInfoLock);
	if (requested == 0) {
		return;
	}
	nanoseconds_to_absolutetime((uint64_t) gFrameInfoLeadUs * NSEC_PER_USEC, &lead);
	scanObserve();
	if (!gPanel.ok || gPanel.period == 0) {
		return;
	}
	now = mach_absolute_time();
	period = gPanel.period;
	next = scanNextStart(now);
	wanted = continuoustime_to_absolutetime(requested) + lead;
	for (unsigned i = 0; i < FRAME_INFO_HELD_MAX && next + period * 3 / 2 < wanted; i++) {
		until = next;
		next += period;
	}
	if (until != 0) {
		uint64_t latch;

		nanoseconds_to_absolutetime(200 * NSEC_PER_USEC, &latch);
		clock_delay_until(until + latch);
		if (target != NULL) {
			*target = until + period;
			fScanLastTarget = *target;
		}
	}
}

/* SWAP's flush has just been written, its GPU work having ended at READY: TAKEN is the readout that will take it (0: unknown). */
void
IOMobileFramebuffer::frameInfoFlushed(uint32_t swap, uint64_t ready, uint64_t taken)
{
	struct FrameInfo * info = &fFrameInfo[swap % FRAME_INFO_SWAPS];

	if (!fFrameInfoOffered) {
		return;
	}
	if (taken == 0) {
		taken = frameInfoNextReadout();
	}
	IOLockLock(fFrameInfoLock);
	if (info->swap == swap) {
		info->ready = ready;
		info->taken = taken;
	}
	IOLockUnlock(fFrameInfoLock);
}

/*
 * SWAP has been taken by the panel, or never will be: it changed nothing, the GPU did not finish in
 * time or it was given up. The window server keeps a record of every swap until it hears of it, so one
 * that is not shown is reported as well, at the time it is reported.
 */
void
IOMobileFramebuffer::frameInfoDone(uint32_t swap, uint64_t ready)
{
	struct FrameInfo * info = &fFrameInfo[swap % FRAME_INFO_SWAPS];
	uint64_t now, lead, nominal, shown, period, values[kFBFrameInfoTags];

	if (!fFrameInfoOffered) {
		return;
	}
	nanoseconds_to_absolutetime((uint64_t) gFrameInfoLeadUs * NSEC_PER_USEC, &lead);
	nanoseconds_to_absolutetime(NSEC_PER_SEC / refreshHz(), &nominal);
	IOLockLock(fFrameInfoLock);
	if (info->swap != swap || gFrameInfo == 0) {
		IOLockUnlock(fFrameInfoLock);
		return;
	}
	if (info->taken == 0) {
		info->ready = ready;
		info->taken = frameInfoNextReadout();
	}
	period = gPanel.period != 0 ? gPanel.period : nominal;
	now = mach_absolute_time();
	shown = info->taken != 0 ? info->taken - lead : now;
	while (shown > now && period != 0) {
		shown -= period;
	}
	values[kFBFrameInfoPresented] = absolutetime_to_continuoustime(shown);
	values[kFBFrameInfoRequested] = info->requested != 0 ? info->requested : values[kFBFrameInfoPresented];
	values[kFBFrameInfoFence] = info->ready != 0 ? absolutetime_to_continuoustime(info->ready) : values[kFBFrameInfoPresented];
	for (unsigned i = 0; i < FRAME_INFO_CLIENTS; i++) {
		if (fFrameInfoClients[i] != NULL) {
			fFrameInfoClients[i]->frameInfo(swap, values);
		}
	}
	info->swap = 0;
	IOLockUnlock(fFrameInfoLock);
	{
		static uint32_t said, count;
		count++;
		if (count <= 5 || count % 300 == 0) {
			IOLog("MiniIOMobileFramebuffer: frame info done %u swap %u shown %llu taken %llu requested %llu sent %llu unsent %llu\n",
			    count, swap, values[kFBFrameInfoPresented], info->taken, info->requested, gFrameInfoSent, gFrameInfoUnsent);
		}
	}
}

/* The owner's fFrameInfoLock is held, which keeps this client from being closed meanwhile. */
void
IOMobileFramebufferUserClient::frameInfo(uint32_t swap, const uint64_t values[kFBFrameInfoTags])
{
	OSAsyncReference64 ref;
	io_user_reference_t args[2 + 2 * kFBFrameInfoTags];
	uint32_t mask = 0, count = 2;

	IOLockLock(fLock);
	if (!fClosed && fCallbacks[kFBNotifyFrameInfo] != 0 && fPorts[kFBNotifyFrameInfo] != NULL) {
		mask = fFrameInfoMask;
		setAsyncReference64(ref, fPorts[kFBNotifyFrameInfo], fCallbacks[kFBNotifyFrameInfo],
		    fRefcons[kFBNotifyFrameInfo], fTask);
	}
	IOLockUnlock(fLock);
	if (mask == 0) {
		return;
	}
	args[0] = mask | kFBFrameInfoSplit;
	args[1] = swap;
	for (unsigned tag = 0; tag < kFBFrameInfoTags; tag++) {
		if (mask & (1u << tag)) {
			args[count++] = (uint32_t) values[tag];
			args[count++] = values[tag] >> 32;
		}
	}
	if (sendAsyncResult64WithOptions(ref, kIOReturnSuccess, args, count,
	    kIOUserNotifyOptionCanDrop) == kIOReturnSuccess) {
		gFrameInfoSent++;
	} else {
		gFrameInfoUnsent++;
	}
}
