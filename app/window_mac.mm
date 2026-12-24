// macOS has a Rect of its own that clashes with ours
#define Rect MacRect
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#undef Rect
#include <SDL3/SDL_metal.h>

#include "window.h"

namespace sf = sameframe;

// holds the panes' layers, and lets the mouse through to SDL's own view
@interface SameFramePanes : NSView
@end

@implementation SameFramePanes
- (BOOL)isFlipped {
    return YES;
}
- (NSView*)hitTest:(NSPoint)__unused point {
    return nil;
}
@end

namespace {

SameFramePanes* panesOf(SDL_Window* window) {
    auto* cocoa = (__bridge NSWindow*)SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    NSView* parent = cocoa.contentView;
    if (!parent) return nil;
    for (NSView* view in parent.subviews) {
        if ([view isKindOfClass:[SameFramePanes class]]) return (SameFramePanes*)view;
    }
    auto* panes = [[SameFramePanes alloc] initWithFrame:parent.bounds];
    panes.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    panes.wantsLayer = YES;
    [parent addSubview:panes];
    return panes;
}

void resize(const ChildWindow& child, const sf::NativeWindow& window, uint32_t width,
            uint32_t height) {
    auto* view = (__bridge NSView*)child.clip.display;
    auto* layer = (__bridge CALayer*)window.window;
    const CGFloat scale = view.window.backingScaleFactor;
    // layers slide to a new size unless told not to
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.contentsScale = scale;
    layer.frame = CGRectMake(0, 0, width / scale, height / scale);
    if ([layer isKindOfClass:[CAMetalLayer class]]) {
        ((CAMetalLayer*)layer).drawableSize = CGSizeMake(width, height);
    }
    [CATransaction commit];
}

}

bool nativeWindow(SDL_Window* window, sf::NativeWindow* out) {
    // SDL keeps this one the same size as the window
    SDL_MetalView view = SDL_Metal_CreateView(window);
    if (!view) return false;
    out->kind = sf::NativeWindow::Kind::MetalLayer;
    out->window = SDL_Metal_GetLayer(view);
    return out->window != nullptr;
}

bool createChildWindow(SDL_Window* parent, uint32_t width, uint32_t height, ChildWindow* out) {
    SameFramePanes* panes = panesOf(parent);
    if (!panes) return false;
    CALayer* clip = [CALayer layer];
    clip.masksToBounds = YES;
    CAMetalLayer* content = [CAMetalLayer layer];
    content.opaque = YES;
    clip.anchorPoint = content.anchorPoint = CGPointZero;
    [clip addSublayer:content];
    [panes.layer insertSublayer:clip atIndex:0];
    out->clip.kind = out->content.kind = sf::NativeWindow::Kind::MetalLayer;
    out->clip.display = (__bridge void*)panes;
    // the layers above keep these alive until destroyChildWindow
    out->clip.window = (__bridge void*)clip;
    out->content.window = (__bridge void*)content;
    clipChildWindow(*out, width, height);
    resizeChildWindow(*out, width, height);
    return true;
}

void resizeChildWindow(const ChildWindow& child, uint32_t width, uint32_t height) {
    resize(child, child.content, width, height);
}

void clipChildWindow(const ChildWindow& child, uint32_t width, uint32_t height) {
    resize(child, child.clip, width, height);
}

void showChildWindow(const ChildWindow& child, bool visible) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    ((__bridge CALayer*)child.clip.window).hidden = !visible;
    [CATransaction commit];
}

void destroyChildWindow(const ChildWindow& child) {
    [(__bridge CALayer*)child.clip.window removeFromSuperlayer];
}
