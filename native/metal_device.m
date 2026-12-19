#import <Metal/Metal.h>
#include <stdbool.h>
#include <stdlib.h>

// GGML registers the default Metal device and compiles its shader library on
// first access. Device listing only needs to know whether that device exists.
bool transcribe_metal_device_visible(void) {
    const char *count = getenv("GGML_METAL_DEVICES");
    if (count && atoi(count) <= 0) return false;
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) return false;
#if !__has_feature(objc_arc)
        [device release];
#endif
        return true;
    }
}
