// SPDX-License-Identifier: GPL-3.0-or-later
// Public AVFoundation/CoreGraphics declarations used by the tiny guest app.
// Read three different timestamps on a worker and check the decoded pixels.
typedef struct { long long value; int scale; unsigned flags; long long epoch; } ProbeTime;
@interface UIImage : NSObject
+ (instancetype)imageWithCGImage:(void*)image;
@end
@interface UIImageView : UIView
- (void)setImage:(UIImage*)image;
@end
@interface NSError : NSObject
- (long)code;
@end
@interface AVURLAsset : NSObject
- (instancetype)initWithURL:(NSURL*)url options:(NSDictionary*)options;
@end
@interface AVAssetImageGenerator : NSObject
- (instancetype)initWithAsset:(AVURLAsset*)asset;
- (void)setRequestedTimeToleranceBefore:(ProbeTime)time;
- (void)setRequestedTimeToleranceAfter:(ProbeTime)time;
- (void*)copyCGImageAtTime:(ProbeTime)time actualTime:(ProbeTime*)actual error:(NSError**)error;
@end
extern ULong CGImageGetWidth(void*);
extern ULong CGImageGetHeight(void*);
extern void CGImageRelease(void*);
extern void *CGColorSpaceCreateDeviceRGB(void);
extern void CGColorSpaceRelease(void*);
extern void *CGBitmapContextCreate(void*, ULong, ULong, ULong, ULong, void*, unsigned);
extern void CGContextDrawImage(void*, Rect, void*);
extern void CGContextRelease(void*);

static UIImageView *_frames[3];
static UIButton *_movie, *_play;
static int _previewIndex;

static Bool verifyFrame(void *image, int channel) {
#ifdef PROBE_HD
    if (CGImageGetWidth(image) != 1280 || CGImageGetHeight(image) != 720) return 0;
#else
    if (CGImageGetWidth(image) != 320 || CGImageGetHeight(image) != 180) return 0;
#endif
    unsigned char rgba[4*16*9] = {0};
    void *space = CGColorSpaceCreateDeviceRGB();
    if (!space) return 0;
    // 32-bit big-endian, premultiplied alpha last.
    void *ctx = CGBitmapContextCreate(rgba, 16, 9, 8, 64, space, 0x4001);
    CGColorSpaceRelease(space);
    if (!ctx) return 0;
    CGContextDrawImage(ctx, (Rect){{0,0},{16,9}}, image);
    CGContextRelease(ctx);
    const unsigned char *pixel = rgba + 4*(4*16+8);
    return pixel[channel] > 145 && pixel[(channel+1)%3] < 110 && pixel[(channel+2)%3] < 110;
}

static void showPreview(UIImage *image) {
    if (_previewIndex < 3) [_frames[_previewIndex++] setImage:image];
}

static void finishMovie(NSString *result) {
    [_movie setTitle:result forState:0];
    [_movie setEnabled:1];
    [_play setEnabled:1];
}

static void sampleMovie(id target) {
    @autoreleasepool {
        NSURL *url = [[NSBundle mainBundle] URLForResource:TEXT("colors") withExtension:TEXT("mp4")];
        AVURLAsset *asset = url ? [[[AVURLAsset alloc] initWithURL:url options:(id)0] autorelease] : (id)0;
        AVAssetImageGenerator *reader = asset ?
            [[[AVAssetImageGenerator alloc] initWithAsset:asset] autorelease] : (id)0;
        ProbeTime zero = {0,1,1,0};
        [reader setRequestedTimeToleranceBefore:zero];
        [reader setRequestedTimeToleranceAfter:zero];
        int passed = 0;
        long code = reader ? 0 : -1;
        for (int i = 0; i < 3 && reader; ++i) {
            NSError *error = (id)0;
            ProbeTime actual = {0};
            void *img = [reader copyCGImageAtTime:(ProbeTime){6*i+2,6,1,0} actualTime:&actual error:&error];
            if (!img) { code = error ? [error code] : -2; break; }
            UIImage *picture = [UIImage imageWithCGImage:img];
            if (picture && verifyFrame(img, i)) ++passed;
            CGImageRelease(img);
            if (picture) [target performSelectorOnMainThread:@selector(previewFrame:)
                                                 withObject:picture waitUntilDone:1];
        }
        NSString *result = code ? [NSString stringWithFormat:TEXT("AV %ld"), code] :
            [NSString stringWithFormat:TEXT("H.264  %d/3"), passed];
        [target performSelectorOnMainThread:@selector(movieDone:) withObject:result waitUntilDone:1];
    }
}

static void startMovie(id target) {
    [_play setEnabled:0];
    [_movie setEnabled:0];
    [_movie setTitle:TEXT("Decoding...") forState:0];
    _previewIndex = 0;
    for (int i = 0; i < 3; ++i) [_frames[i] setImage:(id)0];
    [NSThread detachNewThreadSelector:@selector(sampleMovie:) toTarget:target withObject:(id)0];
}

static void addMovie(id target, UIView *screen, UIButton* counter, UIColor *green, double w, double center) {
    [counter setFrame:(Rect){{24,center+100},{w/2-30,58}}];
    [_count setFrame:(Rect){{0,center-70},{w,70}}];
    [_count setFont:[UIFont boldSystemFontOfSize:48]];
    double width = (w-64)/3;
    for (int i=0; i<3; ++i) {
        _frames[i] = [[UIImageView alloc] initWithFrame:(Rect){{24+i*(width+8),center+12},{width,width*9/16}}];
        [_frames[i] setBackgroundColor:[UIColor whiteColor]];
        [screen addSubview:_frames[i]];
    }
    _movie = [UIButton buttonWithType:1];
    [_movie setFrame:(Rect){{w/2+6,center+100},{w/2-30,58}}];
    [_movie setTitle:TEXT("Test H.264") forState:0];
    [_movie setBackgroundColor:green];
    [_movie setTitleColor:[UIColor whiteColor] forState:0];
    [_movie addTarget:target action:@selector(movie:) forControlEvents:64];
    [screen addSubview:_movie];
}

// Exercise a normal AVPlayer timeline as well as random access above.
// The layer is owned by the view hierarchy. The source is the bundle's
// silent, three-second MP4, never the user's photo library.
@interface NSObject (Timer)
- (void)performSelector:(SEL)selector withObject:(id)value afterDelay:(double)delay;
- (void)release;
@end
@interface CALayer : NSObject
- (void)addSublayer:(CALayer*)layer;
- (void)removeFromSuperlayer;
- (void)setFrame:(Rect)rect;
@end
@interface UIView (Layer)
- (CALayer*)layer;
@end
@interface AVPlayerItem : NSObject
- (long)status;
- (NSError*)error;
@end
@interface AVPlayer : NSObject
- (instancetype)initWithURL:(NSURL*)url;
- (AVPlayerItem*)currentItem;
- (ProbeTime)currentTime;
- (void)play;
- (void)pause;
- (long)status;
@end
@interface AVPlayerLayer : CALayer
+ (instancetype)playerLayerWithPlayer:(AVPlayer*)player;
- (Bool)isReadyForDisplay;
- (void)setPlayer:(AVPlayer*)player;
@end
static AVPlayer *_videoPlayer;
static AVPlayerLayer *_movieLayer;
static CALayer *_hostLayer;
static Rect _movieRect;
static Bool _ready;
static double _startedAt;

static void endPlayback(NSString *label) {
    [_videoPlayer pause];
    [_movieLayer setPlayer:(id)0];
    [_movieLayer removeFromSuperlayer];
    _movieLayer = (id)0;
    [_videoPlayer release];
    _videoPlayer = (id)0;
    [_play setTitle:label forState:0];
    [_play setEnabled:1];
    [_movie setEnabled:1];
}

static void watchPlayback(id target) {
    if (!_videoPlayer) return;
    AVPlayerItem *item = [_videoPlayer currentItem];
    if ([_videoPlayer status] == 2 || [item status] == 2) {
        endPlayback([NSString stringWithFormat:TEXT("AV %ld"), [[item error] code]]);
        return;
    }
    ProbeTime now = [_videoPlayer currentTime];
    double t = (now.flags & 1) && now.scale > 0 ? (double)now.value/now.scale : 0;
    if ([_movieLayer isReadyForDisplay]) _ready = 1;
    if (t >= 2.98) {
        endPlayback(_ready ? TEXT("Played 3s") : TEXT("No display"));
        return;
    }
    if ([[NSDate date] timeIntervalSince1970] - _startedAt > 60) {
        endPlayback(TEXT("Timed out"));
        return;
    }
    if (t > 0) [_play setTitle:[NSString stringWithFormat:TEXT("%.1f s"), t] forState:0];
    [target performSelector:@selector(watchPlayback:) withObject:(id)0 afterDelay:0.12];
}

static void playMovie(id target) {
    if (_videoPlayer) return;
    NSURL *url = [[NSBundle mainBundle] URLForResource:TEXT("colors") withExtension:TEXT("mp4")];
    _videoPlayer = url ? [[AVPlayer alloc] initWithURL:url] : (id)0;
    if (!_videoPlayer) { endPlayback(TEXT("No player")); return; }
    [_play setEnabled:0];
    [_play setTitle:TEXT("Starting...") forState:0];
    [_movie setEnabled:0];
    _movieLayer = [AVPlayerLayer playerLayerWithPlayer:_videoPlayer];
    if (!_movieLayer) { endPlayback(TEXT("No layer")); return; }
    [_movieLayer setFrame:_movieRect];
    [_hostLayer addSublayer:_movieLayer];
    _ready = 0;
    _startedAt = [[NSDate date] timeIntervalSince1970];
    [_videoPlayer play];
    watchPlayback(target);
}

static void addPlayer(id target, UIView *screen, UIButton *sound, UIColor *green, double w, double center) {
    _hostLayer = [screen layer];
    _movieRect = (Rect){{(w - 272)/2, center-69},{272,153}};
    [sound setFrame:(Rect){{24,center+174},{w/2-30,50}}];
    _play = [UIButton buttonWithType:1];
    [_play setFrame:(Rect){{w/2+6,center+174},{w/2-30,50}}];
    [_play setBackgroundColor:[UIColor whiteColor]];
    [_play setTitleColor:green forState:0];
#ifdef PROBE_HD
    [_play setTitle:TEXT("Play 720p") forState:0];
#else
    [_play setTitle:TEXT("Play video") forState:0];
#endif
    [_play addTarget:target action:@selector(playMovie:) forControlEvents:64];
    [screen addSubview:_play];
}
