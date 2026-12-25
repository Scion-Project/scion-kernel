// CommandBufferWaits.h: the two selectors behind "await commands.completed()" and "await commands.scheduled()" of Metal's Swift
// side. Included by NativeBridgeMetalFrontend.mm after NBCommandBuffer. They return at once and call `done` from another thread
// when the buffer is there; a buffer that is already complete is answered too, which a handler added after the commit is not.
//
// After danstronics' NativeBridgeMetalFrontend.mm (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026): without
// them an app that awaits a command buffer is ended by an unknown selector.
#pragma once
@interface NBCommandBuffer (SwiftWaits)
@end
@implementation NBCommandBuffer (SwiftWaits)
- (void)__waitUntilCompletedAsync:(MTLCommandBufferHandler)done {
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{[(id<MTLCommandBuffer>)self waitUntilCompleted];if(done)done((id<MTLCommandBuffer>)self);});
}
- (void)__waitUntilScheduledAsync:(MTLCommandBufferHandler)done {
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{[self waitUntilScheduled];if(done)done((id<MTLCommandBuffer>)self);});
}
@end
