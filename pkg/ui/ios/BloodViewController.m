#import "BloodViewController.h"
#if __has_include("BloodApp.h")
#import "BloodApp.h"
#define BLOOD_IOS_HAS_DEFAULT_APP 1
#else
#define BLOOD_IOS_HAS_DEFAULT_APP 0
#endif
#import "../mac/ui_abi.h"
#import <QuartzCore/CAMetalLayer.h>
#include <malloc/malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// HostEvent on the wire: points in sixteenths, time in monotonic ns.
enum { Tick = 1, Resize, Move, Down, Up, Scroll, Key };
// ui.ios.EV_SELECT: UTF-16 selection ends in a and b.
enum { Select = 256 };
// Internal EV_RESIZE mods bit matching ui.ios.RESIZE_KEEP_TOUCH in surface.blood.
enum { ResizeKeepTouch = 1u << 24 };
// Bit 3 (8) is reserved for host key-handled replies.
enum { WantsFrame = 1, WantsKeyboard = 2, Snapshot = 4, Dragging = 16 };
enum { kLifeSuspend = 1u, kLifeResume = 2u, kLifeLastSuspend = 4u };

// Matches UIScrollViewDecelerationRateNormal (0.998 per ms).
static const double kScrollDecelPerMs = 0.998;
static const double kScrollMinDt = 0.001;
static const double kScrollStaleDt = 0.1;
static const double kScrollMaxStepDt = 0.1;
static const double kScrollVelocityTau = 0.025;
static const double kScrollMinFlingVelocity = 50.0;
static const double kScrollStopVelocity = 10.0;
static const double kScrollMaxVelocity = 8000.0;

@class BloodElement;

@interface BloodSurface : UIView <UITextFieldDelegate>
@property(nonatomic) uint64_t handle;
@property(nonatomic) uint64_t field, mirrored;
@property(nonatomic, copy) NSString *fieldText;
@property(nonatomic) NSRange fieldSelection;
@property(nonatomic) UiMetal *renderer;
@property(nonatomic) NSURL *snapshotURL;
@property(nonatomic) CADisplayLink *link;
@property(nonatomic) UITextField *input;
@property(nonatomic) NSUInteger editorBytes;
@property(nonatomic) NSDictionary<NSNumber *, UIAccessibilityElement *> *elements;
@property(nonatomic, weak) BloodElement *inputElement;
@property(nonatomic, weak) UITouch *finger;
@property(nonatomic) CGPoint origin, previous, samplePoint;
@property(nonatomic) CGPoint velocity, flingVelocity, flingRemainder;
@property(nonatomic) NSTimeInterval lastSampleTime, lastMoveTime;
@property(nonatomic) CFTimeInterval flingTime;
@property(nonatomic) BOOL dragging, controlDrag, hasVelocity, flingActive, flingStarted;
@property(nonatomic) BOOL wantsKeyboard, wantsFrame, mirroring, suspended, retry, inFlight;
@property(nonatomic) BOOL pendingResize, flushingResize, deferResizeFlush;
@property(nonatomic) BloodIosLayoutMode layoutMode;
@property(nonatomic) BOOL hasSentEnv, pendingEnv, hasSentInsets, pendingInsets;
@property(nonatomic) BOOL flushingMeta, hasDeferredPosts;
@property(nonatomic) uint32_t lastEnvFlags;
@property(nonatomic) int32_t lastEnvScaleMilli;
@property(nonatomic) UIView *keyboardProbe;
@property(nonatomic) uint64_t postGen;
@property(nonatomic) BloodIosCallbacks callbacks;
@property(nonatomic) uint32_t pendingScrollEndMods;
@property(nonatomic) CGSize size, pendingSize;
@property(nonatomic) CGFloat scale, pendingScale;
- (BOOL)send:(uint32_t)kind mods:(uint32_t)mods a:(int32_t)a b:(int32_t)b text:(NSData *)text;
- (BOOL)send:(uint32_t)kind mods:(uint32_t)mods a:(int32_t)a b:(int32_t)b
        text:(NSData *)text atNs:(uint64_t)nowNs;
- (void)clearActiveTextInputResponder;
- (void)syncActiveTextInputResponder;
- (void)envDidChange:(NSNotification *)notification;
- (void)keyboardProbeDidLayout;
@end

@interface BloodKeyboardProbe : UIView
@property(nonatomic, weak) BloodSurface *owner;
@end

@implementation BloodKeyboardProbe
- (void)layoutSubviews {
    [super layoutSubviews];
    [self.owner keyboardProbeDidLayout];
}
@end

@interface BloodElement : UIAccessibilityElement
@property(nonatomic) uint64_t node;
@property(nonatomic) uint8_t role;
@property(nonatomic) BOOL readOnly;
@end

static UIAccessibilityTraits a11yTraitsForNode(const UiA11yNode *node) {
    UIAccessibilityTraits traits = UIAccessibilityTraitStaticText;
    if (node->role == UI_A11Y_ROLE_BUTTON || node->role == UI_A11Y_ROLE_SWITCH) {
        traits = UIAccessibilityTraitButton;
        if (node->role == UI_A11Y_ROLE_SWITCH) {
            if (@available(iOS 17.0, *)) {
                traits |= UIAccessibilityTraitToggleButton;
            }
        }
    } else if (node->role == UI_A11Y_ROLE_TEXT_FIELD && !(node->flags & UI_A11Y_FLAG_READ_ONLY)) {
        // Public UIKit defines no text-field trait; clear StaticText (leaving 0,
        // matching UIAccessibilityTraitNone) for editable fields only.
        traits &= ~UIAccessibilityTraitStaticText;
    }
    if (node->flags & UI_A11Y_FLAG_DISABLED) traits |= UIAccessibilityTraitNotEnabled;
    if (node->flags & (UI_A11Y_FLAG_SELECTED | UI_A11Y_FLAG_CHECKED)) traits |= UIAccessibilityTraitSelected;
    return traits;
}

static void setTextInputResponder(BloodElement *e, UITextField *input) {
#if defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED >= 180100
    if (@available(iOS 18.1, *)) {
        e.accessibilityTextInputResponder = input;
    }
#else
    (void)e;
    (void)input;
#endif
}

@implementation BloodElement
- (BOOL)accessibilityActivate {
    if (self.accessibilityTraits & UIAccessibilityTraitNotEnabled) return NO;
    uint32_t action = 0;
    if (self.accessibilityTraits & UIAccessibilityTraitButton) {
        action = UI_A11Y_ACT_PRESS;
    } else if (_role == UI_A11Y_ROLE_TEXT_FIELD && !_readOnly) {
        action = UI_A11Y_ACT_FOCUS;
    } else {
        return NO;
    }
    BloodSurface *surface = self.accessibilityContainer;
    if (surface.elements[@(_node)] != self) return NO;
    return [surface send:UI_EV_A11Y_ACTION mods:action
                       a:(int32_t)_node b:(int32_t)(_node >> 32) text:nil];
}
@end

// Active synchronous borrows keyed by Blood handle (main thread only).
// Never interpret a Blood integer as a native pointer.
static NSMapTable<NSNumber *, BloodSurface *> *activeSurfaces(void) {
    static NSMapTable<NSNumber *, BloodSurface *> *table;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        table = [NSMapTable strongToWeakObjectsMapTable];
    });
    return table;
}

static BloodSurface *surface(uint64_t h) {
    if (!h || !NSThread.isMainThread) return nil;
    BloodSurface *s = [activeSurfaces() objectForKey:@(h)];
    return s && s.inFlight && s.handle == h ? s : nil;
}

#if BLOOD_IOS_HAS_DEFAULT_APP
static uint64_t defaultOpen(const uint8_t *snap, size_t snapLen) {
    return blood_ios_open(snap, (uint64_t)snapLen);
}
static uint32_t defaultEvent(uint64_t handle, uint32_t kind, uint32_t mods, int32_t a, int32_t b,
                             uint64_t nowNs, bool reduceMotion,
                             const uint8_t *payload, size_t payloadLen) {
    return blood_ios_event(handle, kind, mods, a, b, nowNs, reduceMotion,
                           payload, (uint64_t)payloadLen);
}
static uint64_t defaultSnapshot(uint64_t handle, uint8_t *out, size_t cap) {
    return blood_ios_snapshot(handle, out, (uint64_t)cap);
}
static BloodIosCallbacks defaultCallbacks(void) {
    return (BloodIosCallbacks){
        .open = defaultOpen,
        .close = blood_ios_close,
        .event = defaultEvent,
        .snapshot = defaultSnapshot,
        .last_trap_code = blood_last_trap_code,
        .last_trap_msg = blood_last_trap_msg,
    };
}
#else
static BloodIosCallbacks defaultCallbacks(void) {
    return (BloodIosCallbacks){ 0 };
}
#endif

static int32_t lastTrapCode(const BloodIosCallbacks *cb) {
    return cb->last_trap_code ? cb->last_trap_code() : 0;
}

static const char *lastTrapMsg(const BloodIosCallbacks *cb) {
    const char *msg = cb->last_trap_msg ? cb->last_trap_msg() : NULL;
    return msg ? msg : "";
}

// --- Thread-safe bounded async event queue (blood_ui_post_event) ---
// Background threads only touch gPostSlots under gPostLock; they never retain
// or release a BloodSurface, so UIView dealloc always stays on the main thread.
// Handles must be unique across all simultaneously live surfaces; duplicate live
// registrations leave the live slot and its close callback alone. Generations
// reject stale queued events and already-scheduled drains across handle reuse,
// but blood_ui_post_event accepts only a numeric handle and cannot reject a late
// producer that posts after the handle has been reused.
enum {
    kPostMaxSurfaces = 64,
    kPostQueueCap = 256,
};

typedef struct {
    uint32_t kind;
    uint32_t mods;
    int32_t a;
    int32_t b;
} BloodPostedEvent;

typedef struct {
    uint64_t handle;
    uint64_t generation;
    bool (*closeHandle)(uint64_t);
    bool drainScheduled;
    bool wakePending;
    uint32_t head;
    uint32_t count;
    BloodPostedEvent *queue;
} BloodPostSlot;

static pthread_mutex_t gPostLock = PTHREAD_MUTEX_INITIALIZER;
static BloodPostSlot gPostSlots[kPostMaxSurfaces];
static uint64_t gPostNextGen = 0;

// Main-thread-only map keyed by monotonic generation (never by reusable handle).
static NSMapTable<NSNumber *, BloodSurface *> *registeredSurfaces(void) {
    static NSMapTable<NSNumber *, BloodSurface *> *table;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        table = [NSMapTable strongToWeakObjectsMapTable];
    });
    return table;
}

static bool isBareWake(uint32_t kind, uint32_t mods, int32_t a, int32_t b) {
    return kind == BLOOD_IOS_EV_WAKE && mods == 0 && a == 0 && b == 0;
}

typedef enum {
    kPostRegOk = 0,
    kPostRegDuplicate,
    kPostRegShared,
    kPostRegFull,
    kPostRegFailed,
} BloodPostRegStatus;

static uint64_t registerPostSurface(uint64_t handle, BloodSurface *s,
                                    BloodPostRegStatus *statusOut) {
    if (!handle || !s || !NSThread.isMainThread) {
        if (statusOut) *statusOut = kPostRegFailed;
        return 0;
    }
    bool (*closeHandle)(uint64_t) = s.callbacks.close;
    BloodPostedEvent *buf = calloc(kPostQueueCap, sizeof(BloodPostedEvent));
    // Check for a shared handle even if allocation failed: it must not be closed.
    BloodPostRegStatus status = buf ? kPostRegFull : kPostRegFailed;
    uint64_t gen = 0;
    pthread_mutex_lock(&gPostLock);
    size_t target = kPostMaxSurfaces;
    for (size_t i = 0; i < kPostMaxSurfaces; i++) {
        if (gPostSlots[i].handle == handle) {
            status = gPostSlots[i].closeHandle == closeHandle ? kPostRegShared : kPostRegDuplicate;
            target = kPostMaxSurfaces;
            break;
        }
        if (target == kPostMaxSurfaces && gPostSlots[i].handle == 0) target = i;
    }
    if (buf && target < kPostMaxSurfaces) {
        do { gPostNextGen++; } while (gPostNextGen == 0);
        gen = gPostNextGen;
        gPostSlots[target] = (BloodPostSlot){
            .handle = handle,
            .generation = gen,
            .closeHandle = closeHandle,
            .queue = buf,
        };
        buf = NULL;
        status = kPostRegOk;
    }
    pthread_mutex_unlock(&gPostLock);
    free(buf);
    if (gen) [registeredSurfaces() setObject:s forKey:@(gen)];
    if (statusOut) *statusOut = status;
    return gen;
}

static void unregisterPostSurface(uint64_t handle, uint64_t gen) {
    if (!gen) return;
    BloodPostedEvent *oldBuf = NULL;
    pthread_mutex_lock(&gPostLock);
    for (size_t i = 0; i < kPostMaxSurfaces; i++) {
        if (gPostSlots[i].generation == gen && gPostSlots[i].handle == handle) {
            oldBuf = gPostSlots[i].queue;
            memset(&gPostSlots[i], 0, sizeof gPostSlots[i]);
            break;
        }
    }
    pthread_mutex_unlock(&gPostLock);
    free(oldBuf);
    if (NSThread.isMainThread) {
        [registeredSurfaces() removeObjectForKey:@(gen)];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            [registeredSurfaces() removeObjectForKey:@(gen)];
        });
    }
}

// A trap can occur in any callback, including a resize nested inside a posted event.
// Leave a running or enqueued drain scheduled: it owns the next empty-queue check.
static void discardPostedEvents(uint64_t gen) {
    if (!gen) return;
    pthread_mutex_lock(&gPostLock);
    for (size_t i = 0; i < kPostMaxSurfaces; i++) {
        BloodPostSlot *slot = &gPostSlots[i];
        if (slot->generation != gen) continue;
        slot->head = slot->count = 0;
        slot->wakePending = false;
        break;
    }
    pthread_mutex_unlock(&gPostLock);
}

static bool hasSurfaceSize(CGSize size) {
    return size.width > 0 && size.height > 0;
}

static bool canDrainPosts(BloodSurface *s) {
    // resume: clears size until layout updates the existing renderer.
    return !s.suspended && !s.inFlight && s.renderer && s.window && s.handle &&
           hasSurfaceSize(s.size) && !s.pendingResize && !s.flushingResize && !s.flushingMeta &&
           !s.pendingEnv && !s.pendingInsets;
}

static void drainPostedEvents(size_t idx, uint64_t gen) {
    if (idx >= kPostMaxSurfaces || !gen) return;
    BloodSurface *s = [registeredSurfaces() objectForKey:@(gen)];
    if (!s || s.postGen != gen || !s.handle) {
        pthread_mutex_lock(&gPostLock);
        if (gPostSlots[idx].generation == gen) {
            gPostSlots[idx].drainScheduled = false;
            gPostSlots[idx].wakePending = false;
            gPostSlots[idx].head = 0;
            gPostSlots[idx].count = 0;
        }
        pthread_mutex_unlock(&gPostLock);
        return;
    }
    // Snapshot the queued count once so events posted during delivery wait for
    // the next main-queue turn instead of keeping this drain running up to cap.
    uint32_t budget = 0;
    pthread_mutex_lock(&gPostLock);
    if (gPostSlots[idx].generation == gen && gPostSlots[idx].queue) {
        budget = gPostSlots[idx].count;
    }
    if (budget == 0) {
        if (gPostSlots[idx].generation == gen) gPostSlots[idx].drainScheduled = false;
        pthread_mutex_unlock(&gPostLock);
        return;
    }
    pthread_mutex_unlock(&gPostLock);
    for (uint32_t delivered = 0; delivered < budget; delivered++) {
        bool ready = canDrainPosts(s);
        BloodPostedEvent ev = { 0 };
        pthread_mutex_lock(&gPostLock);
        BloodPostSlot *slot = &gPostSlots[idx];
        if (slot->generation != gen || !slot->queue || slot->count == 0) {
            if (slot->generation == gen) slot->drainScheduled = false;
            pthread_mutex_unlock(&gPostLock);
            return;
        }
        if (!ready) {
            slot->drainScheduled = false;
            pthread_mutex_unlock(&gPostLock);
            s.hasDeferredPosts = YES;
            return;
        }
        ev = slot->queue[slot->head];
        slot->head = (slot->head + 1u) % kPostQueueCap;
        slot->count--;
        if (isBareWake(ev.kind, ev.mods, ev.a, ev.b)) slot->wakePending = false;
        pthread_mutex_unlock(&gPostLock);

        [s send:ev.kind mods:ev.mods a:ev.a b:ev.b text:nil];
    }
    bool more = false;
    pthread_mutex_lock(&gPostLock);
    if (gPostSlots[idx].generation == gen) {
        if (gPostSlots[idx].count > 0 && gPostSlots[idx].queue) {
            more = true;
        } else {
            gPostSlots[idx].drainScheduled = false;
        }
    }
    pthread_mutex_unlock(&gPostLock);
    if (more) {
        dispatch_async(dispatch_get_main_queue(), ^{
            drainPostedEvents(idx, gen);
        });
    }
}

static void schedulePostedDrainIfNeeded(uint64_t gen) {
    if (!gen) return;
    bool needDispatch = false;
    size_t idx = 0;
    pthread_mutex_lock(&gPostLock);
    for (size_t i = 0; i < kPostMaxSurfaces; i++) {
        if (gPostSlots[i].generation == gen) {
            if (gPostSlots[i].count > 0 && !gPostSlots[i].drainScheduled) {
                gPostSlots[i].drainScheduled = true;
                needDispatch = true;
                idx = i;
            }
            break;
        }
    }
    pthread_mutex_unlock(&gPostLock);
    if (needDispatch) {
        dispatch_async(dispatch_get_main_queue(), ^{
            drainPostedEvents(idx, gen);
        });
    }
}

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    if (!host || !kind || kind > UINT32_MAX || mods > UINT32_MAX ||
        a < INT32_MIN || a > INT32_MAX || b < INT32_MIN || b > INT32_MAX) {
        return 0;
    }
    uint32_t k = (uint32_t)kind;
    uint32_t m = (uint32_t)mods;
    int32_t ia = (int32_t)a;
    int32_t ib = (int32_t)b;
    bool bareWake = isBareWake(k, m, ia, ib);
    bool accepted = false;
    bool needDispatch = false;
    size_t idx = 0;
    uint64_t gen = 0;
    pthread_mutex_lock(&gPostLock);
    for (size_t i = 0; i < kPostMaxSurfaces; i++) {
        BloodPostSlot *slot = &gPostSlots[i];
        if (slot->handle != host || !slot->queue) continue;
        if (bareWake && slot->wakePending) {
            accepted = true;
        } else if (slot->count < kPostQueueCap) {
            uint32_t pos = (slot->head + slot->count) % kPostQueueCap;
            slot->queue[pos] = (BloodPostedEvent){ .kind = k, .mods = m, .a = ia, .b = ib };
            slot->count++;
            if (bareWake) slot->wakePending = true;
            accepted = true;
        }
        if (accepted && !slot->drainScheduled) {
            slot->drainScheduled = true;
            needDispatch = true;
            idx = i;
            gen = slot->generation;
        }
        break;
    }
    pthread_mutex_unlock(&gPostLock);
    if (needDispatch) {
        dispatch_async(dispatch_get_main_queue(), ^{
            drainPostedEvents(idx, gen);
        });
    }
    return accepted ? 1u : 0u;
}

float blood_ui_measure_text(uint64_t h, const uint8_t *p, uint64_t n, float pt, uint64_t weight,
                            const uint8_t *family, uint64_t len) {
    return ui_metal_measure_text(surface(h).renderer, p, n, pt, (uint32_t)weight, family, len);
}

uint64_t blood_ui_font_metrics(uint64_t h, float size_pt, uint64_t face, float *out, uint64_t out_cap) {
    BloodSurface *s = surface(h);
    if (!s || !s.renderer || !out || out_cap < 4u || face > UINT32_MAX) return 0;
    float m[4] = { 0 };
    if (!ui_metal_font_metrics(s.renderer, size_pt, (uint32_t)face, m)) return 0;
    memcpy(out, m, sizeof m);
    return 4;
}

// Return 0 so pkg/ui/field/offsets.blood falls back to bidi_offsets over blood_ui_measure_text.
uint64_t blood_ui_field_offsets(uint64_t host, const uint8_t *text_ptr, uint64_t text_len,
                                float size_pt, uint64_t face, const uint64_t *bytes_ptr,
                                uint64_t bytes_len, float *out_ptr, uint64_t out_len) {
    (void)host; (void)text_ptr; (void)text_len; (void)size_pt; (void)face;
    (void)bytes_ptr; (void)bytes_len; (void)out_ptr; (void)out_len;
    return 0;
}

uint64_t blood_ui_image(uint64_t host, uint64_t image, const uint8_t *rgba, uint64_t rgba_len,
                        uint64_t w, uint64_t h) {
    BloodSurface *s = surface(host);
    if (!s || !s.renderer || image > UINT32_MAX || w > UINT32_MAX || h > UINT32_MAX) return 0;
    uint32_t got;
    @autoreleasepool {
        got = ui_metal_upload_image(s.renderer, (uint32_t)image, rgba, rgba_len,
                                    (uint32_t)w, (uint32_t)h);
    }
    return got;
}

uint64_t blood_ui_image_release(uint64_t host, uint64_t image) {
    BloodSurface *s = surface(host);
    if (!s || !s.renderer || image == 0 || image > UINT32_MAX) return 0;
    @autoreleasepool {
        ui_metal_release_image(s.renderer, (uint32_t)image);
    }
    return 1;
}

uint64_t blood_ui_toggle_fullscreen(uint64_t h) { (void)h; return 0; }

uint64_t blood_ui_present_frame(uint64_t h, const QuadInst *q, uint64_t nq, const TriInst *tri, uint64_t nt,
    const IconRun *icons, uint64_t ni, const TextRun *runs, uint64_t nr, const uint8_t *bytes, uint64_t nb,
    const StrokeInst *lines, uint64_t nl, const ImageInst *images, uint64_t nm, const ClipRect *clips, uint64_t nc,
    uint64_t flags, uint64_t sidebar) {
    BloodSurface *s = surface(h);
    // Accept known PresentArgs.flags bits: active (0x1), frame kind (0x6), offscreen (0x8), sync tx (0x10).
    const uint64_t known_flags = 1uLL | 6uLL | (uint64_t)UI_PRESENT_OFFSCREEN | (uint64_t)UI_PRESENT_SYNC_TX;
    if (!s || (flags & ~known_flags) != 0uLL || sidebar ||
        (nq | nt | ni | nr | nl | nm | nc) > UINT32_MAX || (nm && !images)) return 0;
    bool offscreen = (flags & UI_PRESENT_OFFSCREEN) != 0uLL;
    bool sync_tx = ((flags & UI_PRESENT_SYNC_TX) != 0uLL) && [NSThread isMainThread];
    // Extend a solid root behind the safe area, using the same linear sRGB as Metal.
    if (!offscreen && nq && q[0].fill[3] == 1 &&
        s.size.width > 0 && s.size.height > 0 &&
        q[0].rect[2] >= s.size.width && q[0].rect[3] >= s.size.height) {
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceLinearSRGB);
        CGFloat rgba[] = {q[0].fill[0], q[0].fill[1], q[0].fill[2], 1};
        CGColorRef color = CGColorCreate(space, rgba);
        s.superview.backgroundColor = [UIColor colorWithCGColor:color];
        CGColorRelease(color);
        CGColorSpaceRelease(space);
    }
    uint64_t dropped = ui_metal_dropped_frames(s.renderer);
    uint64_t us = ui_metal_render_frame(s.renderer, q, (uint32_t)nq, tri, (uint32_t)nt, icons, (uint32_t)ni,
        runs, (uint32_t)nr, bytes, nb, lines, (uint32_t)nl, images, (uint32_t)nm, clips, (uint32_t)nc,
        0, (sync_tx ? UI_METAL_FRAME_SYNC : 0u) | (offscreen ? UI_METAL_FRAME_OFFSCREEN : 0u));
    if (sync_tx) ui_metal_trace_sync_tx(s.renderer, 8u, false, 0uLL);
    s.retry = ui_metal_dropped_frames(s.renderer) != dropped;
    return us;
}

static NSString *span(const uint8_t *p, uint64_t n, uint32_t start, uint32_t size) {
    if (!size || start > n || size > n - start) return nil;
    return [[NSString alloc] initWithBytes:p + start length:size encoding:NSUTF8StringEncoding];
}

uint64_t blood_ui_a11y_update(uint64_t h, const UiA11yNode *nodes, uint64_t count,
    const uint64_t *removed, uint64_t removedCount, const uint8_t *p, uint64_t n, uint64_t focus, uint64_t focusChanged) {
    (void)removed; (void)focus; (void)focusChanged;
    BloodSurface *s = surface(h);
    // ui.ios.Surface.frame submits the full clipped visible() snapshot, so removed IDs are already absent from nodes.
    if (!s || count > UINT32_MAX || (count && !nodes) || (removedCount && !removed) || (n && !p)) return 0;
    // Focused single-line editor sync: a lone zero-area TextField pushed after visible(), never exposed to VoiceOver.
    BOOL editor = count == 1 && nodes[0].role == UI_A11Y_ROLE_TEXT_FIELD && nodes[0].w == 0.0f && nodes[0].h == 0.0f;
    if (editor) {
        s.field = nodes[0].id;
        s.fieldText = nodes[0].value_len ? (span(p, n, nodes[0].value_at, nodes[0].value_len) ?: @"") : @"";
        uint32_t lo = nodes[0].pos_in_set;
        uint32_t hi = nodes[0].set_size >= lo ? nodes[0].set_size : lo;
        s.fieldSelection = NSMakeRange(lo, hi - lo);
        return 1;
    }
    s.field = 0;
    s.fieldText = nil;
    s.fieldSelection = NSMakeRange(0, 0);
    NSArray *prevOrdered = s.accessibilityElements;
    BOOL layoutChanged = (prevOrdered == nil && count > 0) || (prevOrdered.count != count);
    NSMutableArray *ordered = [NSMutableArray arrayWithCapacity:(NSUInteger)count];
    NSMutableDictionary *next = [NSMutableDictionary dictionaryWithCapacity:(NSUInteger)count];
    for (uint64_t i = 0; i < count; i++) {
        const UiA11yNode *node = &nodes[i];
        NSNumber *key = @(node->id);
        BloodElement *existing = (BloodElement *)s.elements[key];
        BloodElement *e = existing ?: [[BloodElement alloc] initWithAccessibilityContainer:s];
        CGRect frame = CGRectMake(node->x, node->y, node->w, node->h);
        if (!layoutChanged && (!existing || prevOrdered[(NSUInteger)i] != e ||
            !CGRectEqualToRect(e.accessibilityFrameInContainerSpace, frame))) {
            layoutChanged = YES;
        }
        e.node = node->id;
        e.role = node->role;
        e.readOnly = (node->flags & UI_A11Y_FLAG_READ_ONLY) != 0;
        e.accessibilityLabel = span(p, n, node->label_at, node->label_len);
        e.accessibilityValue = span(p, n, node->value_at, node->value_len);
        e.accessibilityTraits = a11yTraitsForNode(node);
        e.accessibilityFrameInContainerSpace = frame;
        next[key] = e;
        [ordered addObject:e];
    }
    s.elements = next;
    s.accessibilityElements = ordered;
    if (layoutChanged) {
        UIAccessibilityPostNotification(UIAccessibilityLayoutChangedNotification, nil);
    }
    return 1;
}

uint64_t blood_ui_a11y_announce(uint64_t h, const uint8_t *p, uint64_t n, uint64_t polite) {
    BloodSurface *s = surface(h);
    if (!s || !p || !n || n > UINT32_MAX) return 0;
    NSString *msg = span(p, n, 0, (uint32_t)n);
    if (!msg.length) return 0;
    NSAttributedString *attr = [[NSAttributedString alloc]
        initWithString:msg
            attributes:@{UIAccessibilitySpeechAttributeQueueAnnouncement: @(polite != 0)}];
    UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, attr);
    return 1;
}

uint64_t blood_ui_set_ime_cursor(uint64_t h, const UiImeCursor *cursor, uint64_t count) {
    BloodSurface *s = surface(h);
    if (!s || count != 1 || !cursor) return 0;
    if (cursor->active) {
        uint32_t lo = cursor->sel_start;
        uint32_t hi = cursor->sel_end >= lo ? cursor->sel_end : lo;
        s.fieldSelection = NSMakeRange(lo, hi - lo);
    }
    return 1;
}

static int32_t fixed(CGFloat x) {
    if (!isfinite(x)) return 0;
    double scaled = (double)x * 16.0;
    if (scaled >= (double)INT32_MAX) return INT32_MAX;
    if (scaled <= (double)INT32_MIN) return INT32_MIN;
    return (int32_t)lrint(scaled);
}

static uint32_t scrollMods(uint32_t phase, uint32_t momentumPhase) {
    return UI_WHEEL_PRECISE
        | (phase << UI_WHEEL_PHASE_SHIFT)
        | (momentumPhase << UI_WHEEL_MOMENTUM_SHIFT);
}

static BOOL validSurfaceGeometry(CGSize size, CGFloat scale) {
    return isfinite(size.width) && isfinite(size.height) &&
           size.width >= 1 && size.height >= 1 &&
           size.width <= (CGFloat)UINT32_MAX && size.height <= (CGFloat)UINT32_MAX &&
           isfinite((float)scale) && (float)scale > 0.0f;
}

// --- Environment (BLOOD_IOS_EV_ENV) and ViewportInsets (BLOOD_IOS_EV_INSETS) ---
static const double kBodyBasePt = 17.0;
static const int32_t kTextScaleMinMilli = 500;
static const int32_t kTextScaleMaxMilli = 5000;
static const int32_t kTextScaleDefaultMilli = 1000;

typedef struct {
    uint32_t flags;
    int32_t scaleMilli;
} BloodEnvSnapshot;

typedef struct {
    float left;
    float top;
    float right;
    float bottom;
    float keyboardHeight;
} BloodInsetsSnapshot;

static int32_t textScaleMilliForTraits(UITraitCollection *traits) {
    UIFontMetrics *metrics = [UIFontMetrics metricsForTextStyle:UIFontTextStyleBody];
    if (!metrics) return kTextScaleDefaultMilli;
    CGFloat scaled = [metrics scaledValueForValue:(CGFloat)kBodyBasePt
                   compatibleWithTraitCollection:traits];
    double milli = ((double)scaled / kBodyBasePt) * 1000.0;
    if (!isfinite(milli) || milli <= 0.0) return kTextScaleDefaultMilli;
    if (milli <= (double)kTextScaleMinMilli) return kTextScaleMinMilli;
    if (milli >= (double)kTextScaleMaxMilli) return kTextScaleMaxMilli;
    return (int32_t)llround(milli);
}

static float sanitizeInset(CGFloat v) {
    if (!isfinite(v) || v <= 0.0) return 0.0f;
    float f = (float)v;
    return (isfinite(f) && f > 0.0f) ? f : 0.0f;
}

static bool insetsEqual(BloodInsetsSnapshot a, BloodInsetsSnapshot b) {
    return a.left == b.left && a.top == b.top && a.right == b.right &&
           a.bottom == b.bottom && a.keyboardHeight == b.keyboardHeight;
}

static void storeF32LE(uint8_t *dst, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof bits);
    dst[0] = (uint8_t)(bits & 0xFFu);
    dst[1] = (uint8_t)((bits >> 8) & 0xFFu);
    dst[2] = (uint8_t)((bits >> 16) & 0xFFu);
    dst[3] = (uint8_t)((bits >> 24) & 0xFFu);
}

static void encodeInsetsLE(BloodInsetsSnapshot ins, uint8_t out[BLOOD_IOS_VIEWPORT_INSETS_BYTES]) {
    storeF32LE(out + 0, ins.left);
    storeF32LE(out + 4, ins.top);
    storeF32LE(out + 8, ins.right);
    storeF32LE(out + 12, ins.bottom);
    storeF32LE(out + 16, ins.keyboardHeight);
}

@interface BloodSurface ()
- (void)applySuspend;
- (void)applyResume;
@end

// Non-UIView notification relay so posting threads retain only this helper and
// never load or release BloodSurface off the main thread.
@interface BloodSurfaceObserver : NSObject
- (instancetype)initWithSurface:(BloodSurface *)surface;
- (void)enqueueLifecycle:(BOOL)suspend;
- (void)enqueueEnvChange;
- (void)invalidate;
@end

@implementation BloodSurfaceObserver {
    __weak BloodSurface *_surface;
    _Atomic uint32_t _pendingLifecycle;
    _Atomic bool _pendingEnv;
    NSArray<id<NSObject>> *_tokens;
}

- (instancetype)initWithSurface:(BloodSurface *)surface {
    if (!(self = [super init])) return nil;
    _surface = surface;
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    __weak BloodSurfaceObserver *weakSelf = self;
    NSMutableArray<id<NSObject>> *tokens = [NSMutableArray arrayWithCapacity:7];
    NSNotificationName suspendNames[] = {
        UIApplicationWillResignActiveNotification,
        NSExtensionHostWillResignActiveNotification,
    };
    for (size_t i = 0; i < 2; i++) {
        [tokens addObject:[nc addObserverForName:suspendNames[i] object:nil queue:nil
                                      usingBlock:^(NSNotification *n) {
            (void)n;
            [weakSelf enqueueLifecycle:YES];
        }]];
    }
    NSNotificationName resumeNames[] = {
        UIApplicationDidBecomeActiveNotification,
        NSExtensionHostDidBecomeActiveNotification,
    };
    for (size_t i = 0; i < 2; i++) {
        [tokens addObject:[nc addObserverForName:resumeNames[i] object:nil queue:nil
                                      usingBlock:^(NSNotification *n) {
            (void)n;
            [weakSelf enqueueLifecycle:NO];
        }]];
    }
    NSNotificationName envNames[] = {
        UIAccessibilityReduceMotionStatusDidChangeNotification,
        UIAccessibilityReduceTransparencyStatusDidChangeNotification,
        UIAccessibilityDarkerSystemColorsStatusDidChangeNotification,
    };
    for (size_t i = 0; i < 3; i++) {
        [tokens addObject:[nc addObserverForName:envNames[i] object:nil queue:nil
                                      usingBlock:^(NSNotification *n) {
            (void)n;
            [weakSelf enqueueEnvChange];
        }]];
    }
    _tokens = [tokens copy];
    return self;
}

- (void)drainLifecycle {
    BloodSurface *s = _surface;
    if (!s) {
        atomic_store_explicit(&_pendingLifecycle, 0u, memory_order_relaxed);
        return;
    }
    for (;;) {
        uint32_t p = atomic_exchange_explicit(&_pendingLifecycle, 0u, memory_order_acq_rel);
        if (!p) return;
        if (p & kLifeLastSuspend) {
            if (p & kLifeResume) [s applyResume];
            [s applySuspend];
        } else {
            if (p & kLifeSuspend) [s applySuspend];
            [s applyResume];
        }
    }
}

- (void)enqueueLifecycle:(BOOL)suspend {
    uint32_t cur = atomic_load_explicit(&_pendingLifecycle, memory_order_relaxed);
    uint32_t bit = suspend ? (kLifeSuspend | kLifeLastSuspend) : kLifeResume;
    while (!atomic_compare_exchange_weak_explicit(
               &_pendingLifecycle, &cur, (cur & (kLifeSuspend | kLifeResume)) | bit,
               memory_order_acq_rel, memory_order_relaxed)) {}
    if (NSThread.isMainThread) {
        [self drainLifecycle];
    } else if (!cur) {
        __weak BloodSurfaceObserver *weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf drainLifecycle]; });
    }
}

- (void)drainEnv {
    if (!atomic_exchange_explicit(&_pendingEnv, false, memory_order_acq_rel)) return;
    BloodSurface *s = _surface;
    [s envDidChange:nil];
}

- (void)enqueueEnvChange {
    if (NSThread.isMainThread) {
        atomic_store_explicit(&_pendingEnv, false, memory_order_release);
        BloodSurface *s = _surface;
        [s envDidChange:nil];
        return;
    }
    if (!atomic_exchange_explicit(&_pendingEnv, true, memory_order_acq_rel)) {
        __weak BloodSurfaceObserver *weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf drainEnv]; });
    }
}

- (void)invalidate {
    _surface = nil;
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    for (id<NSObject> token in _tokens) {
        [nc removeObserver:token];
    }
    _tokens = nil;
}
@end

@implementation BloodSurface {
    BloodSurfaceObserver *_observer;
    BloodInsetsSnapshot _lastInsets;
}
+ (Class)layerClass { return CAMetalLayer.class; }
- (BOOL)canBecomeFirstResponder { return YES; }

- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    _callbacks = defaultCallbacks();
    // Only the system input session lives here. Blood paints the entire field.
    _input = [[UITextField alloc] initWithFrame:CGRectZero];
    _input.autocorrectionType = UITextAutocorrectionTypeNo;
    _input.isAccessibilityElement = NO;
    _input.autocapitalizationType = UITextAutocapitalizationTypeSentences;
    _input.returnKeyType = UIReturnKeyDone;
    _input.delegate = self;
    [self addSubview:_input];
    [self addGestureRecognizer:[[UIHoverGestureRecognizer alloc] initWithTarget:self action:@selector(hover:)]];
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:self selector:@selector(edited:) name:UITextFieldTextDidChangeNotification object:_input];
    _observer = [[BloodSurfaceObserver alloc] initWithSurface:self];
    if (@available(iOS 17.0, *)) {
        [self registerForTraitChanges:@[
            UITraitUserInterfaceStyle.class,
            UITraitPreferredContentSizeCategory.class,
        ] withHandler:^(__kindof id<UITraitEnvironment> traitEnvironment,
                        UITraitCollection *previousCollection) {
            (void)previousCollection;
            [(BloodSurface *)traitEnvironment envDidChange:nil];
        }];
    }
    return self;
}

- (void)setLayoutMode:(BloodIosLayoutMode)layoutMode {
    _layoutMode = (layoutMode == BloodIosLayoutModeEdgeToEdge)
        ? BloodIosLayoutModeEdgeToEdge
        : BloodIosLayoutModeSafeArea;
    if (_layoutMode != BloodIosLayoutModeEdgeToEdge || _keyboardProbe) return;
    // Track only docked keyboard overlap through UIKeyboardLayoutGuide so
    // dismissal, rotation, interactive drag, undocked/floating iPad keyboards,
    // other displays, and Stage Manager window moves stay in sync with UIKit.
    UIKeyboardLayoutGuide *guide = self.keyboardLayoutGuide;
    guide.followsUndockedKeyboard = NO;
    if (@available(iOS 17.0, *)) {
        guide.usesBottomSafeArea = NO;
    }
    BloodKeyboardProbe *probe = [[BloodKeyboardProbe alloc] initWithFrame:CGRectZero];
    probe.owner = self;
    probe.hidden = YES;
    probe.userInteractionEnabled = NO;
    probe.isAccessibilityElement = NO;
    probe.translatesAutoresizingMaskIntoConstraints = NO;
    [self addSubview:probe];
    [NSLayoutConstraint activateConstraints:@[
        [probe.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [probe.trailingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [probe.topAnchor constraintEqualToAnchor:guide.topAnchor],
        [probe.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
    ]];
    _keyboardProbe = probe;
}

- (void)didMoveToWindow {
    [super didMoveToWindow];
    [_link invalidate];
    _link = nil;
    if (!self.window) {
        if (_layoutMode == BloodIosLayoutModeEdgeToEdge) {
            _keyboardProbe.bounds = CGRectZero;
            if (!lastTrapCode(&_callbacks)) _pendingInsets = YES;
        }
        [self clearActiveTextInputResponder];
        [self suspend:nil];
        return;
    }
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    _link.paused = YES;
    [self updateLinkFrameRate];
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    [self resume:nil];
}

- (void)dealloc {
    [_observer invalidate];
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self clearActiveTextInputResponder];
    if (_postGen) {
        unregisterPostSurface(_handle, _postGen);
        _postGen = 0;
    }
    if (_handle) {
        uint64_t h = _handle;
        _handle = 0;
        if (_callbacks.close) _callbacks.close(h);
    }
    if (_renderer) ui_metal_destroy(_renderer);
}

- (BloodEnvSnapshot)currentEnv {
    uint32_t flags = 0;
    if (UIAccessibilityIsReduceMotionEnabled()) flags |= BLOOD_IOS_ENV_FLAG_REDUCE_MOTION;
    if (UIAccessibilityIsReduceTransparencyEnabled()) {
        flags |= BLOOD_IOS_ENV_FLAG_REDUCE_TRANSPARENCY;
    }
    if (UIAccessibilityDarkerSystemColorsEnabled()) {
        flags |= BLOOD_IOS_ENV_FLAG_INCREASE_CONTRAST;
    }
    UITraitCollection *traits = self.traitCollection;
    if (traits && traits.userInterfaceStyle == UIUserInterfaceStyleDark) {
        flags |= BLOOD_IOS_ENV_FLAG_DARK;
    }
    return (BloodEnvSnapshot){ .flags = flags, .scaleMilli = textScaleMilliForTraits(traits) };
}

- (float)currentKeyboardHeight {
    if (_layoutMode != BloodIosLayoutModeEdgeToEdge || !_keyboardProbe || !self.window) return 0.0f;
    CGFloat maxH = self.bounds.size.height;
    if (!isfinite(maxH) || maxH <= 0.0) return 0.0f;
    CGFloat h = _keyboardProbe.bounds.size.height;
    if (!isfinite(h) || h <= 0.0) return 0.0f;
    if (h > maxH) h = maxH;
    if (@available(iOS 17.0, *)) {
        return sanitizeInset(h);
    }
    // Before iOS 17 usesBottomSafeArea is unavailable, so an offscreen guide
    // rests at safeAreaLayoutGuide.bottomAnchor instead of the bottom edge.
    CGFloat safeBottom = self.safeAreaInsets.bottom;
    if (isfinite(safeBottom) && safeBottom > 0.0 && h <= safeBottom + 0.5) {
        return 0.0f;
    }
    return sanitizeInset(h);
}

- (BloodInsetsSnapshot)currentInsets {
    UIEdgeInsets sa = self.safeAreaInsets;
    return (BloodInsetsSnapshot){
        .left = sanitizeInset(sa.left),
        .top = sanitizeInset(sa.top),
        .right = sanitizeInset(sa.right),
        .bottom = sanitizeInset(sa.bottom),
        .keyboardHeight = [self currentKeyboardHeight],
    };
}

- (void)resumeDeferredPosts {
    if (!_hasDeferredPosts || !canDrainPosts(self)) return;
    _hasDeferredPosts = NO;
    schedulePostedDrainIfNeeded(_postGen);
}

- (void)flushPendingEnvAndInsets {
    if (_flushingMeta || _inFlight || _suspended || _flushingResize || _deferResizeFlush ||
        !_renderer || !_handle || !self.window || !hasSurfaceSize(_size)) return;
    _flushingMeta = YES;
    for (int pass = 0; pass < 8 && (_pendingEnv || _pendingInsets); pass++) {
        if (_suspended || !_renderer || !_handle || !self.window || !hasSurfaceSize(_size)) break;
        if (_pendingEnv) {
            _pendingEnv = NO;
            BloodEnvSnapshot env = [self currentEnv];
            if (!_hasSentEnv || env.flags != _lastEnvFlags ||
                env.scaleMilli != _lastEnvScaleMilli) {
                if (![self send:BLOOD_IOS_EV_ENV mods:env.flags a:env.scaleMilli b:0 text:nil]) {
                    if (!_suspended && !lastTrapCode(&_callbacks)) _pendingEnv = YES;
                    break;
                }
                _hasSentEnv = YES;
                _lastEnvFlags = env.flags;
                _lastEnvScaleMilli = env.scaleMilli;
            }
            continue;
        }
        if (_pendingInsets) {
            _pendingInsets = NO;
            if (_layoutMode != BloodIosLayoutModeEdgeToEdge) continue;
            BloodInsetsSnapshot ins = [self currentInsets];
            if (!_hasSentInsets || !insetsEqual(ins, _lastInsets)) {
                uint8_t wire[BLOOD_IOS_VIEWPORT_INSETS_BYTES];
                encodeInsetsLE(ins, wire);
                NSData *payload = [NSData dataWithBytes:wire length:sizeof wire];
                if (![self send:BLOOD_IOS_EV_INSETS mods:0 a:0 b:0 text:payload]) {
                    if (!_suspended && !lastTrapCode(&_callbacks)) _pendingInsets = YES;
                    break;
                }
                _hasSentInsets = YES;
                _lastInsets = ins;
            }
        }
    }
    _flushingMeta = NO;
    [self resumeDeferredPosts];
    [self updateLinkPaused];
}

- (void)envDidChange:(NSNotification *)notification {
    (void)notification;
    if (!NSThread.isMainThread) {
        [_observer enqueueEnvChange];
        return;
    }
    _pendingEnv = YES;
    [self flushPendingEnvAndInsets];
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    if (_layoutMode != BloodIosLayoutModeEdgeToEdge) return;
    _pendingInsets = YES;
    [self flushPendingEnvAndInsets];
}

- (void)keyboardProbeDidLayout {
    if (_layoutMode != BloodIosLayoutModeEdgeToEdge || lastTrapCode(&_callbacks)) return;
    _pendingInsets = YES;
    [self flushPendingEnvAndInsets];
}

- (void)clearFling {
    _flingActive = NO;
    _flingStarted = NO;
    _flingVelocity = CGPointZero;
    _flingRemainder = CGPointZero;
    _flingTime = 0;
}

// Returns NO only when a terminal Scroll was attempted and send: returned NO.
- (BOOL)stopFlingWithPhase:(uint32_t)momentumPhase atNs:(uint64_t)nowNs {
    BOOL notify = _flingActive && _flingStarted && momentumPhase != UI_WHEEL_PHASE_NONE;
    [self clearFling];
    if (!notify) {
        [self updateLinkPaused];
        return YES;
    }
    if (![self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_NONE, momentumPhase)
                  a:0 b:0 text:nil atNs:nowNs]) {
        [self updateLinkPaused];
        return NO;
    }
    return YES;
}

- (void)updateLinkFrameRate {
    if (!_link) return;
    NSInteger maxHz = self.window.screen.maximumFramesPerSecond;
    if (maxHz > 60) {
        float maxFps = (float)maxHz;
        // Match shell_mac.m's 80 Hz floor, clamped so min <= preferred <= max.
        float minFps = fminf(80.0f, maxFps);
        _link.preferredFrameRateRange = CAFrameRateRangeMake(minFps, maxFps, maxFps);
    } else {
        _link.preferredFrameRateRange = CAFrameRateRangeDefault;
    }
}

- (void)updateLinkPaused {
    BOOL canDispatch = _callbacks.event && (_handle || _callbacks.open);
    BOOL ready = _renderer && _handle && self.window && hasSurfaceSize(_size);
    BOOL pendingWork = ready && (_pendingEnv || _pendingInsets || _retry ||
                                 _flingActive || _wantsFrame);
    _link.paused = _suspended || !canDispatch || (!_pendingResize && !pendingWork);
}

// Returns NO when a pending terminal Scroll could not be sent (suspended or send: returned NO).
- (BOOL)flushPendingScrollEnd {
    uint32_t mods = _pendingScrollEndMods;
    if (!mods) return YES;
    if (_suspended) return NO;
    _pendingScrollEndMods = 0;
    if (!_renderer) return YES;
    if (![self send:Scroll mods:mods a:0 b:0 text:nil]) {
        if (!_suspended && !lastTrapCode(&_callbacks)) _pendingScrollEndMods = mods;
        return NO;
    }
    return YES;
}

- (void)applySuspend {
    if (_dragging) {
        _pendingScrollEndMods = scrollMods(UI_WHEEL_PHASE_CANCELLED, UI_WHEEL_PHASE_NONE);
    } else if (_flingActive && _flingStarted) {
        _pendingScrollEndMods = scrollMods(UI_WHEEL_PHASE_NONE, UI_WHEEL_PHASE_ENDED);
    }
    _finger = nil;
    _controlDrag = NO;
    _dragging = NO;
    _hasVelocity = NO;
    _velocity = CGPointZero;
    _pendingResize = NO;
    _retry = NO;
    _wantsFrame = NO;
    [self clearFling];
    _suspended = YES;
    _link.paused = YES;
}

- (void)applyResume {
    _size = CGSizeZero;
    _suspended = NO;
    [self updateLinkFrameRate];
    _pendingEnv = YES;
    if (_layoutMode == BloodIosLayoutModeEdgeToEdge) _pendingInsets = YES;
    [self updateLinkPaused];
    [self setNeedsLayout];
}

- (void)suspend:(NSNotification *)n { (void)n; [_observer enqueueLifecycle:YES]; }
- (void)resume:(NSNotification *)n { (void)n; [_observer enqueueLifecycle:NO]; }

- (void)applyResize:(CGSize)size scale:(CGFloat)scale {
    _pendingResize = NO;
    if (_suspended || !self.window || !validSurfaceGeometry(size, scale)) {
        [self updateLinkPaused];
        return;
    }
    if (!_callbacks.event || (!_handle && !_callbacks.open)) {
        if (!_handle) NSLog(@"Cannot open Blood snapshot: missing open or event callback");
        _retry = NO;
        [self updateLinkPaused];
        return;
    }
    BOOL wasFlushing = _flushingResize;
    _flushingResize = YES;
    if (!_handle) {
        NSData *data = _snapshotURL ? [NSData dataWithContentsOfURL:_snapshotURL] : nil;
        uint64_t opened = _callbacks.open((const uint8_t *)data.bytes, (size_t)data.length);
        if (!opened) {
            NSLog(@"Cannot open Blood snapshot: %s", lastTrapMsg(&_callbacks));
            _pendingResize = NO;
            _flushingResize = wasFlushing;
            [self updateLinkPaused];
            return;
        }
        BloodPostRegStatus reg = kPostRegFailed;
        uint64_t gen = registerPostSurface(opened, self, &reg);
        if (!gen) {
            if (reg == kPostRegDuplicate || reg == kPostRegShared) {
                NSLog(@"Cannot register Blood surface handle %llu: already live",
                      (unsigned long long)opened);
            } else {
                NSLog(@"Cannot register Blood surface handle %llu: event queue unavailable",
                      (unsigned long long)opened);
            }
            if (reg != kPostRegShared && _callbacks.close) _callbacks.close(opened);
            _pendingResize = NO;
            _flushingResize = wasFlushing;
            [self updateLinkPaused];
            return;
        }
        _handle = opened;
        _postGen = gen;
        _pendingEnv = YES;
        if (_layoutMode == BloodIosLayoutModeEdgeToEdge) _pendingInsets = YES;
    }
    BOOL changed = !CGSizeEqualToSize(_size, size) || _scale != scale;
    // Release a scroll or fling interrupted by suspend before resizing or delivering Resize.
    if (_pendingScrollEndMods) {
        BOOL ok = [self flushPendingScrollEnd];
        if (!ok || _suspended || !self.window) {
            // A trap drops the terminal Scroll before resume restores the viewport.
            // While flushing, capture the latest bounds for the next display tick.
            if (!ok && !_pendingScrollEndMods && !_suspended && self.window) {
                [self resizeToBounds];
                if (_pendingResize) _pendingEnv = YES;
            }
            _flushingResize = wasFlushing;
            [self updateLinkPaused];
            return;
        }
        if (_pendingResize) {
            size = _pendingSize;
            scale = _pendingScale;
            _pendingResize = NO;
            if (!validSurfaceGeometry(size, scale)) {
                _flushingResize = wasFlushing;
                [self updateLinkPaused];
                return;
            }
            changed = !CGSizeEqualToSize(_size, size) || _scale != scale;
        }
    }
    // End any active fling before resizing Metal so its frame stays at the old viewport size.
    if (changed && _flingActive) {
        if (_renderer) {
            BOOL ok = [self stopFlingWithPhase:UI_WHEEL_PHASE_ENDED
                                          atNs:(uint64_t)(CACurrentMediaTime() * 1e9)];
            if (!ok || _suspended || !self.window) {
                _flushingResize = wasFlushing;
                [self updateLinkPaused];
                return;
            }
            if (_pendingResize) {
                size = _pendingSize;
                scale = _pendingScale;
                _pendingResize = NO;
                if (!validSurfaceGeometry(size, scale)) {
                    _flushingResize = wasFlushing;
                    [self updateLinkPaused];
                    return;
                }
                changed = !CGSizeEqualToSize(_size, size) || _scale != scale;
            }
        } else {
            [self clearFling];
        }
    }
    if (_renderer && !changed) {
        _flushingResize = wasFlushing;
        if (!wasFlushing && !_suspended && !lastTrapCode(&_callbacks) &&
            (_pendingEnv || _pendingInsets)) {
            [self flushPendingEnvAndInsets];
        } else {
            [self updateLinkPaused];
        }
        [self resumeDeferredPosts];
        return;
    }
    if (!_renderer) {
        _renderer = ui_metal_create((__bridge void *)self.layer, size.width, size.height, scale,
                                    false);
        if (!_renderer) {
            NSLog(@"Cannot initialize Metal");
            _flushingResize = wasFlushing;
            [self updateLinkPaused];
            return;
        }
    } else {
        ui_metal_resize(_renderer, size.width, size.height, scale);
    }
    _size = size;
    _scale = scale;
    if (_layoutMode == BloodIosLayoutModeEdgeToEdge) _pendingInsets = YES;
    uint32_t mods = _finger ? ResizeKeepTouch : 0;
    if (![self send:Resize mods:mods a:fixed(size.width) b:fixed(size.height) text:nil] &&
        !_suspended && _callbacks.event && !lastTrapCode(&_callbacks)) {
        _retry = YES;
    }
    _flushingResize = wasFlushing;
    if (_pendingResize && _handle && _renderer &&
        CGSizeEqualToSize(_size, _pendingSize) && _scale == _pendingScale) {
        _pendingResize = NO;
    }
    if (!wasFlushing) {
        if (!_suspended && !lastTrapCode(&_callbacks) && (_pendingEnv || _pendingInsets)) {
            [self flushPendingEnvAndInsets];
        }
        [self updateLinkPaused];
        [self resumeDeferredPosts];
    }
}

- (void)flushPendingResize {
    if (!_pendingResize || _inFlight || _suspended || _flushingResize || _deferResizeFlush) return;
    [self applyResize:_pendingSize scale:_pendingScale];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self resizeToBounds];
}

- (void)resizeToBounds {
    CGSize size = CGSizeMake(floor(self.bounds.size.width), floor(self.bounds.size.height));
    CGFloat scale = self.window.screen.scale;
    if (_suspended || !self.window || !validSurfaceGeometry(size, scale)) return;
    // Record reentrant geometry before the equality shortcut so A->B->A drops stale B.
    if (_inFlight || _flushingResize || _deferResizeFlush) {
        _pendingResize = YES;
        _pendingSize = size;
        _pendingScale = scale;
        if (_layoutMode == BloodIosLayoutModeEdgeToEdge) _pendingInsets = YES;
        return;
    }
    if (_handle && _renderer && CGSizeEqualToSize(_size, size) && _scale == scale) {
        _pendingResize = NO;
        if (_layoutMode == BloodIosLayoutModeEdgeToEdge && !lastTrapCode(&_callbacks)) {
            _pendingInsets = YES;
            [self flushPendingEnvAndInsets];
        }
        [self resumeDeferredPosts];
        return;
    }
    [self applyResize:size scale:scale];
}

- (void)stepFlingAt:(CFTimeInterval)now {
    if (!isfinite(now) || now <= 0) now = CACurrentMediaTime();
    if (!isfinite(_flingTime) || _flingTime <= 0 || now <= _flingTime) {
        _flingTime = now;
        [self updateLinkPaused];
        return;
    }
    double dt = now - _flingTime;
    _flingTime = now;
    if (dt > kScrollMaxStepDt) dt = kScrollMaxStepDt;

    const double lambda = -1000.0 * log(kScrollDecelPerMs);
    double factor = pow(kScrollDecelPerMs, dt * 1000.0);
    double vx0 = _flingVelocity.x;
    double vy0 = _flingVelocity.y;
    double vx1 = vx0 * factor;
    double vy1 = vy0 * factor;
    double dx = (vx0 - vx1) / lambda + _flingRemainder.x;
    double dy = (vy0 - vy1) / lambda + _flingRemainder.y;
    if (!isfinite(vx1) || !isfinite(vy1) || !isfinite(dx) || !isfinite(dy)) {
        [self stopFlingWithPhase:UI_WHEEL_PHASE_ENDED
                            atNs:(uint64_t)(CACurrentMediaTime() * 1e9)];
        return;
    }

    int32_t ax = fixed((CGFloat)dx);
    int32_t ay = fixed((CGFloat)dy);
    _flingRemainder = CGPointMake((CGFloat)(dx - (double)ax / 16.0),
                                  (CGFloat)(dy - (double)ay / 16.0));
    _flingVelocity = CGPointMake((CGFloat)vx1, (CGFloat)vy1);

    if (hypot(vx1, vy1) < kScrollStopVelocity) {
        BOOL wasStarted = _flingStarted;
        [self clearFling];
        BOOL sent = NO;
        if (wasStarted) {
            sent = [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_NONE, UI_WHEEL_PHASE_ENDED)
                            a:ax b:ay text:nil];
        } else if (ax != 0 || ay != 0) {
            sent = [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_NONE, UI_WHEEL_PHASE_BEGAN)
                            a:ax b:ay text:nil];
            if (sent) {
                sent = [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_NONE, UI_WHEEL_PHASE_ENDED)
                                a:0 b:0 text:nil];
            }
        } else {
            sent = [self send:Tick mods:0 a:fixed(_size.width) b:fixed(_size.height) text:nil];
        }
        if (!sent) [self updateLinkPaused];
        return;
    }

    BOOL sent = NO;
    if (ax != 0 || ay != 0) {
        uint32_t phase = _flingStarted ? UI_WHEEL_PHASE_CHANGED : UI_WHEEL_PHASE_BEGAN;
        _flingStarted = YES;
        sent = [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_NONE, phase) a:ax b:ay text:nil];
    } else {
        sent = [self send:Tick mods:0 a:fixed(_size.width) b:fixed(_size.height) text:nil];
    }
    if (!sent) [self updateLinkPaused];
}

- (void)tick:(CADisplayLink *)link {
    if (!_callbacks.event || (!_handle && !_callbacks.open)) {
        _retry = NO;
        [self updateLinkPaused];
        return;
    }
    if (_pendingResize) {
        [self flushPendingResize];
        [self updateLinkPaused];
        return;
    }
    if (_suspended || !_renderer || !_handle || !self.window || !hasSurfaceSize(_size)) {
        [self updateLinkPaused];
        return;
    }
    if (_pendingEnv || _pendingInsets) {
        [self flushPendingEnvAndInsets];
        if (_pendingEnv || _pendingInsets) [self updateLinkPaused];
        return;
    }
    if (_retry) {
        uint32_t mods = _finger ? ResizeKeepTouch : 0;
        if (![self send:Resize mods:mods a:fixed(_size.width) b:fixed(_size.height) text:nil]) {
            [self updateLinkPaused];
        }
        return;
    }
    if (_flingActive) {
        CFTimeInterval now = 0;
        if (link && isfinite(link.targetTimestamp) && link.targetTimestamp > 0) {
            now = link.targetTimestamp;
        } else if (link && isfinite(link.timestamp) && link.timestamp > 0) {
            now = link.timestamp;
        }
        [self stepFlingAt:now];
        return;
    }
    if (![self send:Tick mods:0 a:fixed(_size.width) b:fixed(_size.height) text:nil]) {
        [self updateLinkPaused];
    }
}

- (NSRange)selection {
    NSString *current = _input.text ?: @"";
    UITextRange *r = _input.selectedTextRange;
    if (!r) return NSMakeRange(current.length, 0);
    NSInteger start = [_input offsetFromPosition:_input.beginningOfDocument toPosition:r.start];
    NSInteger len = [_input offsetFromPosition:r.start toPosition:r.end];
    if (start < 0) start = 0;
    if (len < 0) len = 0;
    NSUInteger uStart = MIN((NSUInteger)start, current.length);
    NSUInteger uLen = MIN((NSUInteger)len, current.length - uStart);
    return NSMakeRange(uStart, uLen);
}

// Mirrors Blood's focused field text and selection into the hidden UITextField.
- (void)mirror:(BOOL)edited {
    if (!_fieldText) return;
    BOOL switched = _mirrored != _field;
    if (!switched && _input.markedTextRange) return;
    NSString *current = _input.text ?: @"";
    NSRange at = _fieldSelection;
    if (edited && !switched) {
        // Keep UIKit's caret after an edit; if the app filtered the text, preserve distance from the end.
        at = [self selection];
        if (![current isEqualToString:_fieldText]) {
            NSUInteger tail = current.length >= NSMaxRange(at) ? current.length - NSMaxRange(at) : 0;
            at = NSMakeRange(_fieldText.length > tail ? _fieldText.length - tail : 0, 0);
        }
    }
    BOOL replaced = switched || ![current isEqualToString:_fieldText];
    if (replaced) _input.text = _fieldText;
    _mirrored = _field;
    NSUInteger n = _fieldText.length;
    NSUInteger start = MIN(at.location, n);
    NSUInteger end = MIN(NSMaxRange(at), n);
    NSRange clamped = NSMakeRange(start, end >= start ? end - start : 0);
    if (!replaced && NSEqualRanges(clamped, [self selection])) return;
    UITextPosition *a = [_input positionFromPosition:_input.beginningOfDocument offset:(NSInteger)clamped.location];
    UITextPosition *b = [_input positionFromPosition:_input.beginningOfDocument offset:(NSInteger)NSMaxRange(clamped)];
    if (a && b) _input.selectedTextRange = [_input textRangeFromPosition:a toPosition:b];
}

- (void)clearActiveTextInputResponder {
    BloodElement *prev = _inputElement;
    if (!prev) return;
    setTextInputResponder(prev, nil);
    _inputElement = nil;
}

// Connects the hidden UITextField solely to the currently focused, mirrored,
// enabled, editable text-field element so inactive fields never share it.
- (void)syncActiveTextInputResponder {
    BloodElement *target = nil;
    if (self.window && _wantsKeyboard && _input.isFirstResponder && _field && _mirrored == _field) {
        BloodElement *candidate = (BloodElement *)_elements[@(_field)];
        if (candidate && candidate.role == UI_A11Y_ROLE_TEXT_FIELD && !candidate.readOnly &&
            !(candidate.accessibilityTraits & UIAccessibilityTraitNotEnabled)) {
            target = candidate;
        }
    }
    BloodElement *prev = _inputElement;
    if (prev == target) return;
    if (prev) setTextInputResponder(prev, nil);
    if (target) setTextInputResponder(target, _input);
    _inputElement = target;
}

// Defers opening/closing the software keyboard while a touch is active so
// keyboardLayoutGuide resizes never cancel an in-flight button press or drag.
- (void)syncKeyboard:(BOOL)edited {
    if (_wantsKeyboard) {
        _mirroring = YES;
        if (_input.isFirstResponder) {
            [self mirror:edited];
        } else if (!_finger) {
            [self mirror:NO];
            if ([_input becomeFirstResponder]) [self mirror:NO];
        }
        _mirroring = NO;
    } else if (!_finger && (_input.isFirstResponder || _input.hasText || _mirrored)) {
        _mirroring = YES;
        if (_input.isFirstResponder) [_input resignFirstResponder];
        _input.text = @"";
        _mirrored = 0;
        _mirroring = NO;
    }
    [self syncActiveTextInputResponder];
}

- (BOOL)send:(uint32_t)kind mods:(uint32_t)mods a:(int32_t)a b:(int32_t)b text:(NSData *)text {
    return [self send:kind mods:mods a:a b:b text:text
                 atNs:(uint64_t)(CACurrentMediaTime() * 1e9)];
}

- (BOOL)send:(uint32_t)kind mods:(uint32_t)mods a:(int32_t)a b:(int32_t)b
        text:(NSData *)text atNs:(uint64_t)nowNs {
    if (_suspended || !_renderer || !_handle || !_callbacks.event || !NSThread.isMainThread) {
        return NO;
    }
    if (_inFlight) {
        if (kind == Resize) {
            _pendingResize = YES;
            _pendingSize = CGSizeMake((CGFloat)a / 16.0, (CGFloat)b / 16.0);
            _pendingScale = _scale;
        }
        return NO;
    }
    uint64_t handle = _handle;
    NSNumber *key = @(handle);
    NSMapTable<NSNumber *, BloodSurface *> *active = activeSurfaces();
    if ([active objectForKey:key]) return NO;
    if (kind == Resize) _retry = NO;
    _inFlight = YES;
    [active setObject:self forKey:key];
    uint32_t requests = _callbacks.event(handle, kind, mods, a, b, nowNs,
                                         UIAccessibilityIsReduceMotionEnabled(),
                                         (const uint8_t *)text.bytes, (size_t)text.length);
    if ([active objectForKey:key] == self) [active removeObjectForKey:key];
    _inFlight = NO;
    if (lastTrapCode(&_callbacks)) {
        _hasDeferredPosts = NO;
        discardPostedEvents(_postGen);
        NSLog(@"Blood frame failed: %s", lastTrapMsg(&_callbacks));
        [self clearActiveTextInputResponder];
        [self clearFling];
        _pendingResize = NO;
        _pendingEnv = NO;
        _pendingInsets = NO;
        _pendingScrollEndMods = 0;
        _retry = NO;
        _wantsFrame = NO;
        _link.paused = YES;
        return NO;
    }
    _wantsFrame = (requests & WantsFrame) != 0;
    [self updateLinkPaused];
    if (kind == Down && _finger) _controlDrag = (requests & Dragging) != 0;
    else if (!_finger) _controlDrag = NO;
    if ((requests & Snapshot) && _callbacks.snapshot && _snapshotURL) {
        NSMutableData *data = [NSMutableData dataWithLength:8192];
        uint64_t n = _callbacks.snapshot(_handle, (uint8_t *)data.mutableBytes,
                                         (size_t)data.length);
        if (n > data.length) {
            data.length = n;
            n = _callbacks.snapshot(_handle, (uint8_t *)data.mutableBytes, (size_t)data.length);
        }
        NSError *error = nil;
        if (n && n <= data.length) data.length = n;
        if (!n || n > data.length || ![data writeToURL:_snapshotURL options:NSDataWritingAtomic error:&error])
            NSLog(@"Cannot save Blood snapshot: %@", error);
    }
    _editorBytes = requests >> 8;
    // UIKit may have ended editing before the final keyboard guide update.
    BOOL repeatedRequest = _wantsKeyboard && (requests & WantsKeyboard);
    _wantsKeyboard = (requests & WantsKeyboard) != 0;
    if (kind != BLOOD_IOS_EV_INSETS || !repeatedRequest || _input.isFirstResponder) {
        [self syncKeyboard:kind == UI_EV_COMMIT || kind == UI_EV_PREEDIT];
    }
    if (_pendingResize && !_suspended && !_flushingResize && !_deferResizeFlush) {
        [self flushPendingResize];
    }
    if ((_pendingEnv || _pendingInsets) && !_suspended && !_flushingResize &&
        !_deferResizeFlush && !_flushingMeta) {
        [self flushPendingEnvAndInsets];
    }
    [self resumeDeferredPosts];
    return YES;
}

- (void)point:(uint32_t)kind at:(CGPoint)p {
    [self send:kind mods:0 a:fixed(p.x) b:fixed(p.y) text:nil];
}
- (void)hover:(UIHoverGestureRecognizer *)recognizer {
    if (!_finger) [self point:Move at:recognizer.state == UIGestureRecognizerStateEnded ? CGPointMake(-1, -1) : [recognizer locationInView:self]];
}
- (void)recordVelocityAt:(CGPoint)p time:(NSTimeInterval)t {
    if (!isfinite(t) || !isfinite(_lastSampleTime) || t < _lastSampleTime) {
        _velocity = CGPointZero;
        _hasVelocity = NO;
        if (isfinite(t)) {
            _samplePoint = p;
            _lastSampleTime = t;
        }
        return;
    }
    double dt = t - _lastSampleTime;
    if (dt > kScrollStaleDt) {
        _velocity = CGPointZero;
        _hasVelocity = NO;
        _samplePoint = p;
        _lastSampleTime = t;
        return;
    }
    if (dt < kScrollMinDt) return;
    double dx = p.x - _samplePoint.x;
    double dy = p.y - _samplePoint.y;
    if (dx == 0.0 && dy == 0.0) {
        if (!isfinite(_lastMoveTime) || t - _lastMoveTime > kScrollStaleDt) {
            _velocity = CGPointZero;
            _hasVelocity = NO;
        }
        return;
    }
    double vx = dx / dt;
    double vy = dy / dt;
    if (!isfinite(vx) || !isfinite(vy)) {
        _velocity = CGPointZero;
        _hasVelocity = NO;
        _samplePoint = p;
        _lastSampleTime = t;
        return;
    }
    double speed = hypot(vx, vy);
    if (speed > kScrollMaxVelocity) {
        double s = kScrollMaxVelocity / speed;
        vx *= s;
        vy *= s;
    }
    if (_hasVelocity) {
        double alpha = 1.0 - exp(-dt / kScrollVelocityTau);
        _velocity.x += (CGFloat)((vx - _velocity.x) * alpha);
        _velocity.y += (CGFloat)((vy - _velocity.y) * alpha);
    } else {
        _velocity = CGPointMake((CGFloat)vx, (CGFloat)vy);
        _hasVelocity = YES;
    }
    _samplePoint = p;
    _lastSampleTime = t;
    _lastMoveTime = t;
}
- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_suspended) return;
    UITouch *touch = touches.anyObject;
    if (!touch) return;
    CGPoint p = [touch locationInView:self];
    if (!isfinite(p.x) || !isfinite(p.y)) return;
    _finger = touch;
    _origin = _previous = _samplePoint = p;
    _dragging = _controlDrag = _hasVelocity = NO;
    _velocity = CGPointZero;
    _lastSampleTime = _lastMoveTime = isfinite(touch.timestamp) ? touch.timestamp : 0;
    if (_pendingScrollEndMods) {
        [self flushPendingScrollEnd];
    }
    uint64_t nowNs = (uint64_t)(CACurrentMediaTime() * 1e9);
    if (_flingActive) {
        // Keep Cancelled and Down adjacent so a reentrant resize cannot disarm stop-tap absorption.
        BOOL wasDeferring = _deferResizeFlush;
        _deferResizeFlush = YES;
        [self stopFlingWithPhase:UI_WHEEL_PHASE_CANCELLED atNs:nowNs];
        _deferResizeFlush = wasDeferring;
    }
    [self send:Down mods:0 a:fixed(_origin.x) b:fixed(_origin.y) text:nil atNs:nowNs];
}
- (void)track:(UITouch *)touch ending:(BOOL)ending {
    CGPoint p = [touch locationInView:self];
    if (!isfinite(p.x) || !isfinite(p.y)) {
        _velocity = CGPointZero;
        _hasVelocity = NO;
        if (ending && _dragging) {
            [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_ENDED, UI_WHEEL_PHASE_NONE)
                     a:0 b:0 text:nil];
        }
        return;
    }
    if (_controlDrag) {
        if (!CGPointEqualToPoint(p, _previous)) {
            _previous = p;
            [self point:Move at:p];
        }
        return;
    }
    [self recordVelocityAt:p time:touch.timestamp];
    BOOL began = NO;
    if (!_dragging && hypot(p.x - _origin.x, p.y - _origin.y) > 7) {
        _dragging = YES;
        began = YES;
        [self point:UI_EV_BLUR at:_origin];
    }
    if (_dragging) {
        // EV_SCROLL uses content-motion sign (+a right, +b down, matching AppKit).
        int32_t ax = fixed(p.x - _previous.x);
        int32_t ay = fixed(p.y - _previous.y);
        _previous = p;
        if (ending) {
            if (began || ax != 0 || ay != 0) {
                uint32_t phase = began ? UI_WHEEL_PHASE_BEGAN : UI_WHEEL_PHASE_CHANGED;
                [self send:Scroll mods:scrollMods(phase, UI_WHEEL_PHASE_NONE)
                         a:ax b:ay text:nil];
            }
            [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_ENDED, UI_WHEEL_PHASE_NONE)
                     a:0 b:0 text:nil];
        } else {
            uint32_t phase = began ? UI_WHEEL_PHASE_BEGAN : UI_WHEEL_PHASE_CHANGED;
            [self send:Scroll mods:scrollMods(phase, UI_WHEEL_PHASE_NONE) a:ax b:ay text:nil];
        }
    }
}
- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_finger && [touches containsObject:_finger]) [self track:_finger ending:NO];
}
- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_finger || ![touches containsObject:_finger]) return;
    UITouch *touch = _finger;
    [self track:touch ending:YES];
    BOOL wasDragging = _dragging;
    BOOL hasVel = _hasVelocity;
    CGPoint vel = _velocity;
    NSTimeInterval lastMove = _lastMoveTime;
    NSTimeInterval endTime = touch.timestamp;
    _finger = nil;
    _controlDrag = NO;
    _dragging = NO;
    _hasVelocity = NO;
    _velocity = CGPointZero;
    if (!wasDragging) {
        [self point:Up at:[touch locationInView:self]];
        return;
    }
    BOOL fresh = hasVel && isfinite(endTime) && isfinite(lastMove) &&
                 endTime >= lastMove && (endTime - lastMove) <= kScrollStaleDt;
    if (fresh && isfinite(vel.x) && isfinite(vel.y) &&
        hypot(vel.x, vel.y) >= kScrollMinFlingVelocity &&
        !_suspended && _renderer && _handle && !lastTrapCode(&_callbacks)) {
        _flingVelocity = vel;
        _flingRemainder = CGPointZero;
        _flingTime = endTime > 0 ? endTime : CACurrentMediaTime();
        _flingActive = YES;
        _flingStarted = NO;
        [self updateLinkPaused];
    }
    [self syncKeyboard:NO];
}
- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_finger || (touches && ![touches containsObject:_finger])) return;
    BOOL wasDragging = _dragging;
    _finger = nil;
    _controlDrag = NO;
    _dragging = NO;
    _hasVelocity = NO;
    _velocity = CGPointZero;
    [self clearFling];
    if (wasDragging) {
        [self send:Scroll mods:scrollMods(UI_WHEEL_PHASE_CANCELLED, UI_WHEEL_PHASE_NONE)
                 a:0 b:0 text:nil];
    }
    [self point:UI_EV_BLUR at:_origin];
}
- (BOOL)accessibilityScroll:(UIAccessibilityScrollDirection)direction {
    if (direction != UIAccessibilityScrollDirectionDown && direction != UIAccessibilityScrollDirectionUp) return NO;
    if (_flingActive) {
        BOOL ok = [self stopFlingWithPhase:UI_WHEEL_PHASE_ENDED
                                      atNs:(uint64_t)(CACurrentMediaTime() * 1e9)];
        if (!ok || _suspended) return NO;
    }
    [self point:Move at:CGPointMake(_size.width / 2, _size.height / 2)];
    CGFloat delta = _size.height / 3 * (direction == UIAccessibilityScrollDirectionDown ? -1 : 1);
    [self send:Scroll mods:0 a:0 b:fixed(delta) text:nil];
    UIAccessibilityPostNotification(UIAccessibilityPageScrolledNotification, nil);
    return YES;
}
- (void)textFieldDidChangeSelection:(UITextField *)field {
    if (_mirroring || _inFlight || !_wantsKeyboard || _mirrored != _field || !_fieldText || field.markedTextRange) return;
    NSString *current = field.text ?: @"";
    if (![current isEqualToString:_fieldText]) return;
    NSRange r = [self selection];
    if (!NSEqualRanges(r, _fieldSelection)) {
        _fieldSelection = r;
        [self send:Select mods:0 a:(int32_t)r.location b:(int32_t)NSMaxRange(r) text:nil];
    }
}
- (void)edited:(NSNotification *)notification {
    (void)notification;
    if (_mirroring || !_wantsKeyboard) return;
    NSData *text = [(_input.text ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    [self send:_input.markedTextRange ? UI_EV_PREEDIT : UI_EV_COMMIT mods:0 a:0 b:0 text:text];
    [self textFieldDidChangeSelection:_input];
}
- (BOOL)textField:(UITextField *)field shouldChangeCharactersInRange:(NSRange)range replacementString:(NSString *)replacement {
    NSString *current = field.text ?: @"";
    if (NSMaxRange(range) > current.length) return NO;
    NSString *value = [current stringByReplacingCharactersInRange:range withString:replacement];
    NSUInteger oldBytes = [current lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    NSUInteger newBytes = [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    return (newBytes <= _editorBytes || newBytes < oldBytes) &&
           [value rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location == NSNotFound;
}
- (BOOL)textFieldShouldReturn:(UITextField *)field {
    if (!field.markedTextRange) [self send:Key mods:0 a:UI_KEY_ENTER b:0 text:nil];
    return NO;
}
- (void)textFieldDidBeginEditing:(UITextField *)field {
    if (field == _input) [self syncActiveTextInputResponder];
}
- (void)textFieldDidEndEditing:(UITextField *)field {
    if (field == _input) [self clearActiveTextInputResponder];
}
- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    UIKey *key = presses.anyObject.key;
    if (key && (key.keyCode == UIKeyboardHIDUsageKeyboardEscape || key.keyCode == UIKeyboardHIDUsageKeyboardTab ||
                key.keyCode == UIKeyboardHIDUsageKeyboardReturnOrEnter)) {
        int code = key.keyCode == UIKeyboardHIDUsageKeyboardEscape ? UI_KEY_ESCAPE :
            key.keyCode == UIKeyboardHIDUsageKeyboardTab ? UI_KEY_TAB : UI_KEY_ENTER;
        [self send:Key mods:key.modifierFlags & UIKeyModifierShift ? 2 : 0 a:code b:0 text:nil];
    } else [super pressesBegan:presses withEvent:event];
}
@end

@implementation BloodViewController {
    NSURL *_url;
    BloodIosCallbacks _callbacks;
    BOOL _hasCallbacks;
    BloodIosLayoutMode _layoutMode;
}
- (instancetype)initWithSnapshotURL:(NSURL *)url {
    return [self initWithSnapshotURL:url callbacks:NULL layoutMode:BloodIosLayoutModeSafeArea];
}
- (instancetype)initWithCallbacks:(const BloodIosCallbacks *)callbacks
                       layoutMode:(BloodIosLayoutMode)layoutMode {
    return [self initWithSnapshotURL:nil callbacks:callbacks layoutMode:layoutMode];
}
- (instancetype)initWithSnapshotURL:(NSURL *)url
                          callbacks:(const BloodIosCallbacks *)callbacks
                         layoutMode:(BloodIosLayoutMode)layoutMode {
    if ((self = [super initWithNibName:nil bundle:nil])) {
        _url = url;
        _layoutMode = (layoutMode == BloodIosLayoutModeEdgeToEdge)
            ? BloodIosLayoutModeEdgeToEdge
            : BloodIosLayoutModeSafeArea;
        if (callbacks) {
            _callbacks = *callbacks;
            _hasCallbacks = YES;
        }
    }
    return self;
}
- (void)viewDidLoad {
    [super viewDidLoad];
    BloodSurface *surface = [[BloodSurface alloc] initWithFrame:CGRectZero];
    surface.snapshotURL = _url;
    if (_hasCallbacks) surface.callbacks = _callbacks;
    surface.layoutMode = _layoutMode;
    surface.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:surface];
    switch (_layoutMode) {
    case BloodIosLayoutModeEdgeToEdge:
        [NSLayoutConstraint activateConstraints:@[
            [surface.topAnchor constraintEqualToAnchor:self.view.topAnchor],
            [surface.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
            [surface.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
            [surface.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor]
        ]];
        break;
    case BloodIosLayoutModeSafeArea: {
        UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
        [NSLayoutConstraint activateConstraints:@[
            [surface.topAnchor constraintEqualToAnchor:safe.topAnchor],
            [surface.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
            [surface.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
            [surface.bottomAnchor constraintEqualToAnchor:self.view.keyboardLayoutGuide.topAnchor]
        ]];
        break;
    }
    }
}
- (void)didReceiveMemoryWarning {
    [super didReceiveMemoryWarning];
    // Omit blood_thread_leave(): an unrelated Blood @export may be active on
    // the main thread if native code reentered UIKit.
    (void)malloc_zone_pressure_relief(NULL, 0);
}
@end
