// SPDX-License-Identifier: GPL-3.0-or-later
// Small, independently linked iOS application for the install / launch test.
// Only the public declarations used below are needed on the Windows builder.
typedef struct { double x, y; } Point;
typedef struct { double width, height; } Size;
typedef struct { Point origin; Size size; } Rect;
typedef unsigned long ULong;
typedef _Bool Bool;
@class NSString, UIApplication, NSDictionary, NSError, NSData;
__attribute__((objc_root_class))
@interface NSObject
+ (instancetype)alloc;
+ (instancetype)new;
- (instancetype)init;
- (instancetype)autorelease;
- (void)performSelectorOnMainThread:(SEL)sel withObject:(id)argument waitUntilDone:(Bool)wait;
@end
@interface NSString : NSObject
+ (instancetype)stringWithFormat:(NSString*)format, ...;
+ (instancetype)stringWithUTF8String:(const char*)bytes;
- (NSString*)stringByAppendingPathComponent:(NSString*)part;
- (Bool)hasPrefix:(NSString*)prefix;
- (Bool)hasSuffix:(NSString*)suffix;
- (Bool)isEqualToString:(NSString*)other;
- (long)compare:(NSString*)other;
+ (instancetype)stringWithContentsOfFile:(NSString*)path encoding:(ULong)encoding error:(NSError**)error;
- (NSData*)dataUsingEncoding:(ULong)encoding;
@end
@interface NSDate : NSObject
+ (instancetype)date;
- (double)timeIntervalSince1970;
@end
// Keep the ordinary clang metadata as two independent regression cases.
// Harmony's SDK targets plain arm64. The OS cache uses the arm64e ABI.
#ifdef PROBE_LITERAL_STRINGS
#define TEXT(s) @s
#else
#define TEXT(s) [NSString stringWithUTF8String:s]
#endif
@interface NSURL : NSObject
+ (instancetype)URLWithString:(NSString*)string;
@end
@interface NSBundle : NSObject
+ (instancetype)mainBundle;
- (NSURL*)URLForResource:(NSString*)name withExtension:(NSString*)ext;
@end
@interface AVAudioPlayer : NSObject
- (instancetype)initWithContentsOfURL:(NSURL*)url error:(NSError**)error;
- (Bool)play;
- (Bool)isPlaying;
@end
@interface NSData : NSObject
+ (instancetype)dataWithContentsOfURL:(NSURL*)url;
- (ULong)length;
- (Bool)writeToFile:(NSString*)path options:(ULong)opts error:(NSError**)error;
@end
@interface NSThread : NSObject
+ (void)detachNewThreadSelector:(SEL)sel toTarget:(id)target withObject:(id)argument;
@end
@interface UIResponder : NSObject
@end
@interface UIScreen : NSObject
+ (instancetype)mainScreen;
- (Rect)bounds;
@end
@interface UIColor : NSObject
+ (instancetype)whiteColor;
+ (instancetype)colorWithRed:(double)red green:(double)green blue:(double)blue alpha:(double)alpha;
@end
@interface UIFont : NSObject
+ (instancetype)boldSystemFontOfSize:(double)size;
@end
@interface UIView : UIResponder
- (instancetype)initWithFrame:(Rect)frame;
- (void)setBackgroundColor:(UIColor*)color;
- (void)addSubview:(UIView*)view;
- (void)setFrame:(Rect)frame;
@end
@interface UILabel : UIView
- (void)setText:(NSString*)text;
- (void)setTextColor:(UIColor*)color;
- (void)setFont:(UIFont*)font;
- (void)setTextAlignment:(long)value;
@end
@interface UIButton : UIView
+ (instancetype)buttonWithType:(long)type;
- (void)setTitle:(NSString*)title forState:(ULong)state;
- (void)setEnabled:(Bool)value;
- (void)setTitleColor:(UIColor*)color forState:(ULong)state;
- (void)addTarget:(id)target action:(SEL)action forControlEvents:(ULong)events;
@end
@interface UIViewController : UIResponder
- (UIView*)view;
@end
@interface UIWindow : UIView
- (void)setRootViewController:(UIViewController*)controller;
- (void)makeKeyAndVisible;
@end
extern int UIApplicationMain(int, char**, NSString*, NSString*);
static UIWindow *_window;
static UILabel *_count;
static long _taps;
static AVAudioPlayer *_player;
static UIButton *_web;

static void playTone(UIButton *button) {
    if (!_player) {
        NSURL *file = [[NSBundle mainBundle] URLForResource:TEXT("probe") withExtension:TEXT("wav")];
        if (file) _player = [[AVAudioPlayer alloc] initWithContentsOfURL:file error:0];
    }
    const char *label = !_player ? "Audio: init failed" :
        ([_player isPlaying] || [_player play]) ? "Audio: started" : "Audio: play failed";
    [button setTitle:[NSString stringWithUTF8String:label] forState:0];
}
static void checkWeb(id target) {
    [_web setEnabled:0];
    [_web setTitle:TEXT("Connecting...") forState:0];
    [NSThread detachNewThreadSelector:@selector(fetch:) toTarget:target withObject:(id)0];
}
static void doFetch(id target) {
    @autoreleasepool {
        NSURL *url = [NSURL URLWithString:TEXT("https://example.com/")];
        NSData *data = [NSData dataWithContentsOfURL:url];
        NSString *status = [data length] ?
            [NSString stringWithFormat:TEXT("HTTPS: %lu bytes"), [data length]] : TEXT("HTTPS: failed");
        [target performSelectorOnMainThread:@selector(fetched:) withObject:status waitUntilDone:1];
    }
}
static void webResult(NSString *text) {
    [_web setTitle:text forState:0];
    [_web setEnabled:1];
}

static void addTap(void) {
    [_count setText:[NSString stringWithFormat:TEXT("%ld"), ++_taps]];
}

// Exercise the installed iOS Metal framework. Read back both a partial fill
// with guard bytes and a cleared RGBA render target with padded row stride.
typedef struct { ULong location, length; } Range;
typedef struct { ULong x, y, z; } Origin;
typedef struct { ULong width, height, depth; } Extent;
typedef struct { double red, green, blue, alpha; } ClearColor;
@interface MTLTextureDescriptor : NSObject
+ (instancetype)texture2DDescriptorWithPixelFormat:(ULong)format width:(ULong)w height:(ULong)h mipmapped:(Bool)m;
- (void)setUsage:(ULong)usage;
@end
@interface MTLRenderPassDescriptor : NSObject
+ (instancetype)renderPassDescriptor;
- (id)colorAttachments;
@end
@protocol MetalAPI
- (id)newCommandQueue;
- (id)newBufferWithLength:(ULong)bytes options:(ULong)options;
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor;
- (id)commandBuffer;
- (id)blitCommandEncoder;
- (void)fillBuffer:(id)buffer range:(Range)region value:(unsigned char)byte;
- (void*)contents;
- (id)objectAtIndexedSubscript:(ULong)index;
- (void)setTexture:(id)texture;
- (void)setLoadAction:(ULong)value;
- (void)setStoreAction:(ULong)value;
- (void)setClearColor:(ClearColor)color;
- (id)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor*)desc;
- (void)copyFromTexture:(id)tex sourceSlice:(ULong)slice sourceLevel:(ULong)level
           sourceOrigin:(Origin)origin sourceSize:(Extent)size toBuffer:(id)buffer
      destinationOffset:(ULong)offset destinationBytesPerRow:(ULong)row destinationBytesPerImage:(ULong)image;
- (void)endEncoding;
- (void)commit;
- (void)waitUntilCompleted;
- (ULong)status;
@end
extern id MTLCreateSystemDefaultDevice(void);
static const char *metalTest(void) {
    id dev = MTLCreateSystemDefaultDevice();
    if (!dev) return "Metal: no device";
    id queue = [[dev newCommandQueue] autorelease];
    if (!queue) return "Metal: no queue";
    const ULong n = 65536;
    id buffer = [[dev newBufferWithLength:n options:0] autorelease];
    volatile unsigned char *p = [buffer contents];
    if (!p) return "Metal: buffer unavailable";
    for (ULong i = 0; i < n; ++i) p[i] = 0x35;
    id cmd = [queue commandBuffer];
    id blit = [cmd blitCommandEncoder];
    if (!blit) return "Metal: no blit encoder";
    [blit fillBuffer:buffer range:(Range){256,n-512} value:0xa7];
    [blit endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
    if ([cmd status] != 4) return "Metal: fill failed";
    for (ULong i = 0; i < n; ++i) {
        if (p[i] != (i < 256 || i >= n-256 ? 0x35 : 0xa7)) return "Metal: wrong bytes";
    }
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70
                                                                                   width:16 height:16 mipmapped:0];
    [desc setUsage:4];
    id tex = [[dev newTextureWithDescriptor:desc] autorelease];
    if (!tex) return "Blit OK / no texture";
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    id color = [[pass colorAttachments] objectAtIndexedSubscript:0];
    [color setTexture:tex];
    [color setLoadAction:2];
    [color setStoreAction:1];
    [color setClearColor:(ClearColor){1.0,0.0,1.0,1.0}];
    cmd = [queue commandBuffer];
    id draw = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!draw) return "Blit OK / no render pass";
    [draw endEncoding];
    blit = [cmd blitCommandEncoder];
    [blit copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0,0,0}
               sourceSize:(Extent){16,16,1} toBuffer:buffer destinationOffset:0
               destinationBytesPerRow:256 destinationBytesPerImage:4096];
    [blit endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
    if ([cmd status] != 4) return "Blit OK / render failed";
    for (ULong y = 0; y < 16; ++y) {
        for (ULong x = 0; x < 64; ++x)
            if (p[y*256+x] != (x%4 == 1 ? 0 : 255)) return "Blit OK / wrong RGBA";
    }
    return "Metal OK   64 KiB + 256 pixels";
}
static UIButton *_gpu;
static void tryMetal(void) {
    @autoreleasepool {
        [_gpu setTitle:[NSString stringWithUTF8String:metalTest()] forState:0];
    }
}

// Use only this app's Documents/OrchardLab. Pasteboard actions are confined
// to the iOS guest and always require an explicit tap in this window.
extern NSString *NSHomeDirectory(void);
@interface NSArray : NSObject
- (ULong)count;
- (id)objectAtIndex:(ULong)i;
@end
@interface NSDictionary : NSObject
- (id)objectForKey:(NSString*)name;
@end
@interface NSNumber : NSObject
- (ULong)unsignedLongValue;
@end
@interface NSFileManager : NSObject
+ (instancetype)defaultManager;
- (NSArray*)contentsOfDirectoryAtPath:(NSString*)path error:(NSError**)error;
- (NSDictionary*)attributesOfItemAtPath:(NSString*)path error:(NSError**)error;
- (Bool)createDirectoryAtPath:(NSString*)path withIntermediateDirectories:(Bool)flag
                   attributes:(NSDictionary*)attrs error:(NSError**)error;
@end
@interface UIPasteboard : NSObject
+ (instancetype)generalPasteboard;
- (Bool)hasStrings;
- (NSString*)string;
- (void)setString:(NSString*)text;
@end
@interface UITextView : UIView
- (void)setEditable:(Bool)value;
- (void)setSelectable:(Bool)value;
- (void)setText:(NSString*)text;
- (NSString*)text;
- (void)setTextColor:(UIColor*)color;
- (void)setFont:(UIFont*)font;
@end
static UITextView *_received;
static UIButton *_send, *_copy, *_paste;
static Bool _pasted;
static NSString *sharedPath(void) {
    return [NSHomeDirectory() stringByAppendingPathComponent:TEXT("Documents/OrchardLab")];
}

static void displayText(NSString *text, Bool pasted) {
    _pasted = pasted;
    [_received setText:text ?: TEXT("请在鸿蒙「文件」里选中本应用文稿，再发送文本。")];
    [_send setTitle:pasted ? TEXT("回传原文") : TEXT("回传副本") forState:0];
    [_paste setTitle:TEXT("从 iOS 粘贴") forState:0];
    [_copy setTitle:TEXT("复制到 iOS") forState:0];
    Bool available = [[text dataUsingEncoding:4] length] > 0;
    [_copy setEnabled:available];
    [_send setEnabled:available];
}

static void copyTextToIOS(void) {
    NSString *text = [_received text];
    if (![[text dataUsingEncoding:4] length]) return;
    UIPasteboard *board = [UIPasteboard generalPasteboard];
    [board setString:text];
    Bool ok = [[board string] isEqualToString:text];
    [_copy setTitle:ok ? TEXT("已复制到 iOS") : TEXT("复制失败") forState:0];
}

static void pasteTextFromIOS(void) {
    UIPasteboard *board = [UIPasteboard generalPasteboard];
    NSString *text = [board hasStrings] ? [board string] : (id)0;
    ULong bytes = [[text dataUsingEncoding:4] length];
    if (!bytes || bytes > 16384) {
        [_paste setTitle:bytes ? TEXT("超过 16 KiB") : TEXT("未获取到文本") forState:0];
        return;
    }
    // Preview only. Return the exact UTF-8 text only on a separate tap.
    displayText(text, 1);
    [_paste setTitle:TEXT("已粘贴") forState:0];
}

static void readDocument(void) {
    NSString *dir = sharedPath();
    NSFileManager *fm = [NSFileManager defaultManager];
    NSArray *files = [fm contentsOfDirectoryAtPath:dir error:0];
    NSString *latest = (id)0;
    for (ULong i = 0; i < [files count]; ++i) {
        NSString *name = [files objectAtIndex:i];
        if ([name hasPrefix:TEXT("Orchard-")] && [name hasSuffix:TEXT(".txt")] &&
            (!latest || [name compare:latest] > 0)) latest = name;
    }
    NSString *text = (id)0;
    if (latest) {
        NSString *path = [dir stringByAppendingPathComponent:latest];
        NSDictionary *attrs = [fm attributesOfItemAtPath:path error:0];
        if ([[attrs objectForKey:TEXT("NSFileType")] isEqualToString:TEXT("NSFileTypeRegular")] &&
            [[attrs objectForKey:TEXT("NSFileSize")] unsignedLongValue] <= 16384) {
            text = [NSString stringWithContentsOfFile:path encoding:4 error:0];
        }
    }
    displayText(text, 0);
}

static void replyDocument(void) {
    NSString *answer = _pasted ? [_received text] :
        [NSString stringWithFormat:TEXT("来自 iOS 的回执\n%@"), [_received text]];
    NSString *name = [NSString stringWithFormat:_pasted ? TEXT("Paste-%.0f.txt") : TEXT("Probe-%.0f.txt"),
                      [[NSDate date] timeIntervalSince1970]];
    NSString *path = [sharedPath() stringByAppendingPathComponent:name];
    NSData *bytes = [answer dataUsingEncoding:4];
    // NSDataWritingWithoutOverwriting. Never replace a user's file.
    Bool ok = [bytes length] && [bytes length] <= 16384 &&
              [[NSFileManager defaultManager] createDirectoryAtPath:sharedPath()
                  withIntermediateDirectories:1 attributes:(id)0 error:0] &&
              [bytes writeToFile:path options:2 error:0];
    [_send setTitle:ok ? TEXT("已写回") : TEXT("写入失败") forState:0];
    if (ok) [_send setEnabled:0];
}

static void addDocumentControls(id target, UIView *screen, UIColor *green, double w, double center) {
    if (center < 332) return;
    double top = center - 338;
    _received = [[UITextView alloc] initWithFrame:(Rect){{24,top},{w-48,104}}];
    [_received setTextColor:green];
    [_received setFont:[UIFont boldSystemFontOfSize:16]];
    [_received setBackgroundColor:[UIColor whiteColor]];
    [_received setEditable:0];
    [_received setSelectable:1];
    [_received setText:TEXT("文稿 · 读取后可长按选择文本")];
    [screen addSubview:_received];
    NSString *labels[] = {TEXT("读取最新文本"), TEXT("回传副本"), TEXT("复制到 iOS"), TEXT("从 iOS 粘贴")};
    SEL actions[] = {@selector(readText:), @selector(reply:), @selector(copyText:), @selector(pasteText:)};
    for (int i=0; i<4; ++i) {
        UIButton *button = [UIButton buttonWithType:1];
        [button setFrame:(Rect){{24+(i%2)*(w/2-18),top+113+(i/2)*54},{w/2-30,46}}];
        [button setBackgroundColor:[UIColor whiteColor]];
        [button setTitleColor:green forState:0];
        [button setTitle:labels[i] forState:0];
        [button addTarget:target action:actions[i] forControlEvents:64];
        if (i==1) _send = button;
        if (i==2) _copy = button;
        if (i==3) _paste = button;
        if (i==1 || i==2) [button setEnabled:0];
        [screen addSubview:button];
    }
}

#ifdef PROBE_VIDEO
#include "video_probe.h"
#endif

static Bool showWindow(id target) {
    Rect r = [[UIScreen mainScreen] bounds];
    double w = r.size.width, center = r.size.height * 0.48;
    _window = [[UIWindow alloc] initWithFrame:r];
    UIViewController *root = [UIViewController new];
    UIView *screen = [root view];
    UIColor *green = [UIColor colorWithRed:0.05 green:0.32 blue:0.24 alpha:1];
    [screen setBackgroundColor:[UIColor colorWithRed:0.94 green:0.98 blue:0.93 alpha:1]];
    UILabel *title = [[UILabel alloc] initWithFrame:(Rect){{0,center-113},{w,44}}];
#ifdef PROBE_ABI_TEST
    [title setText:TEXT("Orchard ABI")];
#else
    [title setText:TEXT("Orchard Probe")];
#endif
    [title setTextColor:green];
    [title setTextAlignment:1];
    [title setFont:[UIFont boldSystemFontOfSize:28]];
    [screen addSubview:title];
    addDocumentControls(target, screen, green, w, center);
    _count = [[UILabel alloc] initWithFrame:(Rect){{0,center-68},{w,124}}];
    [_count setFont:[UIFont boldSystemFontOfSize:84]];
    [_count setTextAlignment:1];
    [_count setTextColor:green];
    [_count setText:TEXT("0")];
    [screen addSubview:_count];
    UIButton *button = [UIButton buttonWithType:1];
    [button setFrame:(Rect){{42,center+100},{w-84,58}}];
    [button setTitle:TEXT("Tap +1") forState:0];
    [button setBackgroundColor:green];
    [button setTitleColor:[UIColor whiteColor] forState:0];
    [button addTarget:target action:@selector(increment:) forControlEvents:64];
    [screen addSubview:button];
#ifdef PROBE_VIDEO
    addMovie(target, screen, button, green, w, center);
#endif

    UIButton *sound = [UIButton buttonWithType:1];
    [sound setFrame:(Rect){{42,center+174},{w-84,50}}];
    [sound setTitle:TEXT("Play test tone") forState:0];
    [sound setTitleColor:green forState:0];
    [sound setBackgroundColor:[UIColor whiteColor]];
    [sound addTarget:target action:@selector(tone:) forControlEvents:64];
    [screen addSubview:sound];
#ifdef PROBE_VIDEO
    addPlayer(target, screen, sound, green, w, center);
#endif
    _web = [UIButton buttonWithType:1];
    [_web setFrame:(Rect){{42,center+240},{w-84,50}}];
    [_web setTitle:TEXT("HTTPS   example.com") forState:0];
    [_web setTitleColor:green forState:0];
    [_web setBackgroundColor:[UIColor whiteColor]];
    [_web addTarget:target action:@selector(check:) forControlEvents:64];
    [screen addSubview:_web];
    _gpu = [UIButton buttonWithType:1];
    [_gpu setFrame:(Rect){{24,center+306},{w-48,50}}];
    [_gpu setTitle:TEXT("Test Metal") forState:0];
    [_gpu setTitleColor:green forState:0];
    [_gpu setBackgroundColor:[UIColor whiteColor]];
    [_gpu addTarget:target action:@selector(metal:) forControlEvents:64];
    [screen addSubview:_gpu];
    [_window setRootViewController:root];
    [_window makeKeyAndVisible];
    return 1;
}

#ifdef PROBE_STATIC_CLASS
@interface OrchardDelegate : UIResponder
@end
@implementation OrchardDelegate
- (UIWindow*)window { return _window; }
- (void)setWindow:(UIWindow*)w { _window = w; }
- (void)increment:(id)sender { (void)sender; addTap(); }
- (void)readText:(id)sender { (void)sender; readDocument(); }
- (void)copyText:(id)sender { (void)sender; copyTextToIOS(); }
- (void)pasteText:(id)sender { (void)sender; pasteTextFromIOS(); }
- (void)reply:(id)sender { (void)sender; replyDocument(); }
- (void)metal:(id)sender { (void)sender; tryMetal(); }
#ifdef PROBE_VIDEO
- (void)movie:(id)sender { (void)sender; startMovie(self); }
- (void)playMovie:(id)sender { (void)sender; playMovie(self); }
- (void)watchPlayback:(id)sender { (void)sender; watchPlayback(self); }
- (void)sampleMovie:(id)sender { (void)sender; sampleMovie(self); }
- (void)previewFrame:(UIImage*)image { showPreview(image); }
- (void)movieDone:(NSString*)status { finishMovie(status); }
#endif
- (void)tone:(UIButton*)sender { playTone(sender); }
- (void)check:(id)sender { (void)sender; checkWeb(self); }
- (void)fetch:(id)sender { (void)sender; doFetch(self); }
- (void)fetched:(NSString*)result { webResult(result); }
- (Bool)application:(UIApplication*)app didFinishLaunchingWithOptions:(NSDictionary*)options {
    (void)app;
    (void)options;
    return showWindow(self);
}
@end
#else
// Have the guest Objective-C runtime create the class and own its metadata.
// IMPs cross the arm64e callback boundary, as in Honguo's mac-input port.
typedef void (*MethodFn)(void);
extern Class objc_getClass(const char*);
extern Class objc_allocateClassPair(Class, const char*, ULong);
extern void objc_registerClassPair(Class);
extern Bool class_addMethod(Class, SEL, MethodFn, const char*);
extern SEL sel_registerName(const char*);

static MethodFn callback(MethodFn imp) {
#if !__has_feature(ptrauth_calls)
    __asm__(".arch_extension pauth\n paciza %0" : "+r"(imp));
#endif
    return imp;
}
static UIWindow *getWindow(id self, SEL sel) { (void)self; (void)sel; return _window; }
static void setWindow(id self, SEL sel, UIWindow* w) { (void)self; (void)sel; _window = w; }
static void increment(id self, SEL sel, id sender) { (void)self; (void)sel; (void)sender; addTap(); }
static void readText(id self, SEL sel, id sender) { (void)self; (void)sel; (void)sender; readDocument(); }
static void copyText(id self, SEL sel, id sender) { (void)self; (void)sel; (void)sender; copyTextToIOS(); }
static void pasteText(id self, SEL sel, id sender) { (void)self; (void)sel; (void)sender; pasteTextFromIOS(); }
static void reply(id self, SEL sel, id sender) { (void)self; (void)sel; (void)sender; replyDocument(); }
#ifdef PROBE_VIDEO
static void playClip(id self, SEL sel, id sender) { (void)sel; (void)sender; playMovie(self); }
static void checkClip(id self, SEL sel, id sender) { (void)sel; (void)sender; watchPlayback(self); }
static void movie(id self, SEL sel, id sender) { (void)sel; (void)sender; startMovie(self); }
static void decode(id self, SEL sel, id sender) { (void)sel; (void)sender; sampleMovie(self); }
static void preview(id self, SEL sel, UIImage *img) { (void)self; (void)sel; showPreview(img); }
static void movieDone(id self, SEL sel, NSString *status) { (void)self; (void)sel; finishMovie(status); }
#endif
static void metal(id self, SEL sel, id sender) { (void)self; (void)sel; (void)sender; tryMetal(); }
static void tone(id self, SEL sel, UIButton *sender) { (void)self; (void)sel; playTone(sender); }
static void check(id self, SEL sel, id sender) { (void)sel; (void)sender; checkWeb(self); }
static void fetch(id self, SEL sel, id sender) { (void)sel; (void)sender; doFetch(self); }
static void fetched(id self, SEL sel, NSString *text) { (void)self; (void)sel; webResult(text); }
static Bool launch(id self, SEL sel, UIApplication *app, NSDictionary *options) {
    (void)sel; (void)app; (void)options;
    return showWindow(self);
}
static Bool delegateClass(void) {
    Class cls = objc_allocateClassPair(objc_getClass("UIResponder"), "OrchardDelegate", 0);
    if (!cls) return 0;
#define ADD(sel, fn, sig) if (!class_addMethod(cls, sel_registerName(sel), callback((MethodFn)fn), sig)) return 0
    ADD("window", getWindow, "@@:");
    ADD("setWindow:", setWindow, "v@:@");
    ADD("increment:", increment, "v@:@");
    ADD("readText:", readText, "v@:@");
    ADD("copyText:", copyText, "v@:@");
    ADD("pasteText:", pasteText, "v@:@");
    ADD("reply:", reply, "v@:@");
    ADD("tone:", tone, "v@:@");
    ADD("metal:", metal, "v@:@");
#ifdef PROBE_VIDEO
    ADD("movie:", movie, "v@:@");
    ADD("playMovie:", playClip, "v@:@");
    ADD("watchPlayback:", checkClip, "v@:@");
    ADD("sampleMovie:", decode, "v@:@");
    ADD("previewFrame:", preview, "v@:@");
    ADD("movieDone:", movieDone, "v@:@");
#endif
    ADD("check:", check, "v@:@");
    ADD("fetch:", fetch, "v@:@");
    ADD("fetched:", fetched, "v@:@");
    ADD("application:didFinishLaunchingWithOptions:", launch, "B@:@@");
#undef ADD
    objc_registerClassPair(cls);
    return 1;
}
#endif
int main(int argc, char **argv) {
    @autoreleasepool {
#ifndef PROBE_STATIC_CLASS
        if (!delegateClass()) return 2;
#endif
        return UIApplicationMain(argc, argv, (id)0, TEXT("OrchardDelegate"));
    }
}
