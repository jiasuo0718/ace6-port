/* Scale ReplayKit SDR recordings that exceed the Iris encoder limits. */
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#import <objc/runtime.h>
#include <dispatch/dispatch.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

constexpr double kMaxIrisEncoderDimension = 1920.0;
constexpr double kMaxIrisEncoderPixels = 1920.0 * 1080.0;
IMP original_init;

BOOL h264_encoder_available(void)
{
    BOOL available = NO;
    CFArrayRef encoders = nullptr;
    OSStatus status = VTCopyVideoEncoderList(nullptr, &encoders);
    if (status == noErr && encoders) {
        CFIndex count = CFArrayGetCount(encoders);
        for (CFIndex i = 0; i < count; i++) {
            CFDictionaryRef info = (CFDictionaryRef)CFArrayGetValueAtIndex(encoders, i);
            CFNumberRef codec = (CFNumberRef)CFDictionaryGetValue(info, kVTVideoEncoderList_CodecType);
            int32_t type = 0;
            CFStringRef encoder_id = (CFStringRef)CFDictionaryGetValue(info, kVTVideoEncoderList_EncoderID);
            if (codec && CFNumberGetValue(codec, kCFNumberSInt32Type, &type) &&
                (CMVideoCodecType)type == kCMVideoCodecType_H264 && encoder_id &&
                CFEqual(encoder_id, CFSTR("org.hackios.avc.iris"))) {
                available = YES;
                break;
            }
        }
    }
    if (encoders) CFRelease(encoders);
    return available;
}

BOOL fits_iris_encoder(CGSize size)
{
    return fmax(size.width, size.height) <= kMaxIrisEncoderDimension &&
        size.width * size.height <= kMaxIrisEncoderPixels;
}

CGSize scaled_size(CGSize size)
{
    if (fits_iris_encoder(size)) return size;
    double dimension_scale = kMaxIrisEncoderDimension / fmax(size.width, size.height);
    double pixel_scale = sqrt(kMaxIrisEncoderPixels / (size.width * size.height));
    double scale = fmin(1.0, fmin(dimension_scale, pixel_scale));
    double width = floor((size.width * scale + 0.00001) / 2.0) * 2.0;
    double height = floor((size.height * scale + 0.00001) / 2.0) * 2.0;
    return CGSizeMake(fmax(width, 2.0), fmax(height, 2.0));
}

void adjust_writer_format(CGSize *size, id *codec, long setting)
{
    if (setting != 0 || fits_iris_encoder(*size) || !h264_encoder_available()) return;
    id input_codec = *codec;
    if (![input_codec isEqualToString:@"hvc1"] &&
        ![input_codec isEqualToString:@"avc1"]) return;
    *codec = @"avc1";
    *size = scaled_size(*size);
}

id replaced_init(id self, SEL _cmd, CGSize size, id output_path, id codec,
    unsigned int audio_codec, long setting)
{
    adjust_writer_format(&size, &codec, setting);
    return ((id (*)(id, SEL, CGSize, id, id, unsigned int, long))original_init)(
        self, _cmd, size, output_path, codec, audio_codec, setting);
}

void install_hook(void)
{
    static int attempts;
    Class cls = objc_getClass("RPMovieWriter");
    SEL selector = sel_registerName("initWithWindowSize:outputPath:videoCodecType:audioCodecType:assetWriterSetting:");
    Method method = cls ? class_getInstanceMethod(cls, selector) : nullptr;
    if (method) {
        original_init = method_getImplementation(method);
        method_setImplementation(method, (IMP)replaced_init);
        return;
    }
    if (++attempts >= 50) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100LL * NSEC_PER_MSEC),
        dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            install_hook();
        });
}

__attribute__((constructor)) void replaykit_encoder_init(void)
{
    if (strcmp(getprogname(), "replayd") != 0) return;
    install_hook();
}

}
