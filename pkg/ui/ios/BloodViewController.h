#import <UIKit/UIKit.h>
#include "BloodIosAbi.h"

/// Controls how `BloodViewController` sizes its surface relative to system bars.
typedef NS_ENUM(NSInteger, BloodIosLayoutMode) {
    /// Pin the surface inside the safe area and above `keyboardLayoutGuide`.
    BloodIosLayoutModeSafeArea = 0,
    /// Fill the controller view and emit `BLOOD_IOS_EV_INSETS` in points.
    BloodIosLayoutModeEdgeToEdge = 1,
};

/// One Blood window per controller. Link the app's generated BloodApp.h and
/// archive (or pass BloodIosCallbacks), this adapter, and mac/metal_mac.m.
/// Main thread only.
///
/// Handle contract: `open` must return a non-zero handle unique across all
/// simultaneously live BloodViewController surfaces in the process, including
/// across distinct BloodIosCallbacks tables. If registration fails, the surface
/// stays unopened. The controller calls `close` if provided, except when a live
/// owner has the same handle and `close` callback. Distinct close callbacks must
/// release only their own resources. Before reusing a handle, finish teardown
/// and stop all background callers targeting the old handle. Generations discard
/// queued events and pending drains across reuse, not late posts to a reused handle.
///
/// Async event queue limits: at most 64 BloodViewController surfaces may be
/// registered at once in the process, and each surface queues up to 256 posted
/// events (bare `BLOOD_IOS_EV_WAKE` posts coalesce). Registration fails once all
/// 64 slots are live, and `blood_ui_post_event` returns 0 when a full queue
/// cannot accept an event.
///
/// Edge-to-edge insets (`BLOOD_IOS_EV_INSETS`): in
/// `BloodIosLayoutModeEdgeToEdge`, the surface fills the controller's view and
/// reports `left`, `top`, `right`, `bottom`, and `keyboard_height` in points.
/// `keyboard_height` is measured from the bottom edge of the surface (via
/// `keyboardLayoutGuide` with `followsUndockedKeyboard = NO`, and
/// `usesBottomSafeArea = NO` on iOS 17+) and includes the `bottom` safe-area
/// inset; consumers should use `max(bottom, keyboard_height)` rather than
/// adding the two values.
@interface BloodViewController : UIViewController
@property(nonatomic, readonly) BloodIosLayoutMode layoutMode;
- (instancetype)initWithSnapshotURL:(NSURL *)url;
- (instancetype)initWithCallbacks:(const BloodIosCallbacks *)callbacks
                       layoutMode:(BloodIosLayoutMode)layoutMode;
- (instancetype)initWithSnapshotURL:(NSURL *)url
                          callbacks:(const BloodIosCallbacks *)callbacks
                         layoutMode:(BloodIosLayoutMode)layoutMode;
@end
