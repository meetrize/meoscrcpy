#import <Cocoa/Cocoa.h>
#import <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static NSImageView *
sc_macos_make_dock_image_view(NSImage *image) {
    NSImageView *view =
        [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, 128, 128)];
    [view setImageScaling:NSImageScaleProportionallyUpOrDown];
    [view setImage:image];
    return view;
}

static NSImage *
sc_macos_nsimage_from_surface(SDL_Surface *surface) {
    if (!surface || surface->w <= 0 || surface->h <= 0) {
        return nil;
    }

    // Round-trip through PNG so Cocoa gets a well-formed bitmap (avoids
    // SDL RGBA byte-order / NSBitmapImageRep mismatches that yield a blank
    // tile while leaving the previous Dock icon unchanged).
    char path[] = "/tmp/scrcpy-dock-icon-XXXXXX.png";
    int fd = mkstemps(path, 4); // keep ".png"
    if (fd < 0) {
        return nil;
    }
    close(fd);

    if (!SDL_SavePNG(surface, path)) {
        unlink(path);
        return nil;
    }

    NSString *nsPath = [NSString stringWithUTF8String:path];
    NSImage *image = [[NSImage alloc] initWithContentsOfFile:nsPath];
    unlink(path);
    return image;
}

static void
sc_macos_apply_dock_image(NSImage *image, SDL_Window *window) {
    if (!image || !NSApp) {
        return;
    }

    [NSApp setApplicationIconImage:image];

    // Force Dock redraw; Cocoa does not always refresh after
    // setApplicationIconImage alone.
    NSDockTile *tile = [NSApp dockTile];
    [tile setContentView:sc_macos_make_dock_image_view(image)];
    [tile display];

    if (!window) {
        return;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    NSWindow *nsw = (__bridge NSWindow *) SDL_GetPointerProperty(
        props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    if (!nsw) {
        return;
    }

    [nsw setMiniwindowImage:image];
    NSDockTile *win_tile = [nsw dockTile];
    [win_tile setContentView:sc_macos_make_dock_image_view(image)];
    [win_tile display];
}

bool
sc_macos_set_app_icon_from_surface(SDL_Surface *surface, SDL_Window *window) {
    NSImage *image = sc_macos_nsimage_from_surface(surface);
    if (!image) {
        return false;
    }

    void (^apply)(void) = ^{
        sc_macos_apply_dock_image(image, window);
    };

    if ([NSThread isMainThread]) {
        apply();
    } else {
        dispatch_sync(dispatch_get_main_queue(), apply);
    }

    return true;
}
