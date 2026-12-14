#import <Cocoa/Cocoa.h>
#import <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Must match MeoLaunch MLTaskbarRuntimeIconNotification
static NSString *const kMeoLaunchRuntimeIconNotification =
    @"com.meetrice.meolaunch.taskbar.runtimeIcon";

static NSImageView *
sc_macos_make_dock_image_view(NSImage *image) {
    NSImageView *view =
        [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, 128, 128)];
    [view setImageScaling:NSImageScaleProportionallyUpOrDown];
    [view setImage:image];
    return view;
}

static NSImage *
sc_macos_nsimage_from_png_path(const char *path) {
    if (!path) {
        return nil;
    }
    NSString *nsPath = [NSString stringWithUTF8String:path];
    return [[NSImage alloc] initWithContentsOfFile:nsPath];
}

static char *
sc_macos_write_icon_png(SDL_Surface *surface) {
    if (!surface || surface->w <= 0 || surface->h <= 0) {
        return NULL;
    }

    char *path = NULL;
    if (asprintf(&path, "/tmp/scrcpy-meolaunch-icon-%d.png", (int) getpid()) < 0) {
        return NULL;
    }
    if (!SDL_SavePNG(surface, path)) {
        free(path);
        return NULL;
    }
    return path;
}

static NSMutableDictionary *
sc_macos_meolaunch_userinfo(void) {
    NSMutableDictionary *info = [NSMutableDictionary dictionary];
    info[@"pid"] = @((int) getpid());

    NSRunningApplication *selfApp = [NSRunningApplication currentApplication];
    NSString *appPath = selfApp.bundleURL.path;
    if (appPath.length == 0) {
        appPath = selfApp.executableURL.path;
    }
    if (appPath.length > 0) {
        info[@"path"] = appPath.stringByStandardizingPath;
    }
    return info;
}

static void
sc_macos_post_meolaunch(NSDictionary *info) {
    if (!info.count) {
        return;
    }
    [[NSDistributedNotificationCenter defaultCenter]
        postNotificationName:kMeoLaunchRuntimeIconNotification
                      object:nil
                    userInfo:info
          deliverImmediately:YES];
}

static void
sc_macos_notify_meolaunch_icon(const char *png_path, const char *title,
                               SDL_Window *window) {
    NSMutableDictionary *info = sc_macos_meolaunch_userinfo();
    if (png_path) {
        info[@"pngPath"] = [NSString stringWithUTF8String:png_path];
    }
    if (title && title[0]) {
        info[@"title"] = [NSString stringWithUTF8String:title];
    }
    if (window) {
        SDL_PropertiesID props = SDL_GetWindowProperties(window);
        NSWindow *nsw = (__bridge NSWindow *) SDL_GetPointerProperty(
            props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        if (nsw) {
            info[@"windowID"] = @((unsigned) nsw.windowNumber);
        }
    }
    sc_macos_post_meolaunch(info);
}

void
sc_macos_notify_window_title(SDL_Window *window, const char *title) {
    if (!title || !title[0]) {
        return;
    }
    NSMutableDictionary *info = sc_macos_meolaunch_userinfo();
    info[@"title"] = [NSString stringWithUTF8String:title];

    void (^post)(void) = ^{
        if (window) {
            SDL_PropertiesID props = SDL_GetWindowProperties(window);
            NSWindow *nsw = (__bridge NSWindow *) SDL_GetPointerProperty(
                props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
            if (nsw) {
                // CGWindowID matches MeoLaunch chip.windowID for per-window titles.
                info[@"windowID"] = @((unsigned) nsw.windowNumber);
            }
        }
        sc_macos_post_meolaunch(info);
    };
    if ([NSThread isMainThread]) {
        post();
    } else {
        dispatch_async(dispatch_get_main_queue(), post);
    }
}

static void
sc_macos_apply_dock_image(NSImage *image, SDL_Window *window) {
    if (!image || !NSApp) {
        return;
    }

    [NSApp setApplicationIconImage:image];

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

void
sc_macos_set_window_transparent(SDL_Window *window, bool transparent) {
    if (!window) {
        return;
    }
    void (^apply)(void) = ^{
        SDL_PropertiesID props = SDL_GetWindowProperties(window);
        NSWindow *nsw = (__bridge NSWindow *) SDL_GetPointerProperty(
            props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        if (!nsw) {
            return;
        }
        [nsw setOpaque:!transparent];
        [nsw setBackgroundColor:transparent ? [NSColor clearColor]
                                            : [NSColor windowBackgroundColor]];
        [nsw setHasShadow:transparent];
    };
    if ([NSThread isMainThread]) {
        apply();
    } else {
        dispatch_sync(dispatch_get_main_queue(), apply);
    }
}

bool
sc_macos_get_window_frame(SDL_Window *window, int *x, int *y, int *w, int *h) {
    if (!window || !x || !y || !w || !h) {
        return false;
    }

    __block bool ok = false;
    __block int bx = 0, by = 0, bw = 0, bh = 0;

    void (^apply)(void) = ^{
        SDL_PropertiesID props = SDL_GetWindowProperties(window);
        NSWindow *nsw = (__bridge NSWindow *) SDL_GetPointerProperty(
            props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        if (!nsw) {
            return;
        }
        NSRect frame = [nsw frame];
        NSScreen *primary = [NSScreen screens].firstObject;
        if (!primary) {
            return;
        }
        CGFloat primary_h = NSHeight(primary.frame);
        // Cocoa bottom-left → SDL top-left
        bx = (int) NSMinX(frame);
        by = (int) (primary_h - NSMaxY(frame));
        bw = (int) NSWidth(frame);
        bh = (int) NSHeight(frame);
        ok = true;
    };

    if ([NSThread isMainThread]) {
        apply();
    } else {
        dispatch_sync(dispatch_get_main_queue(), apply);
    }

    if (!ok) {
        return false;
    }
    *x = bx;
    *y = by;
    *w = bw;
    *h = bh;
    return true;
}

bool
sc_macos_set_app_icon_from_surface(SDL_Surface *surface, SDL_Window *window) {
    char *png_path = sc_macos_write_icon_png(surface);
    if (!png_path) {
        return false;
    }

    NSImage *image = sc_macos_nsimage_from_png_path(png_path);
    if (!image) {
        free(png_path);
        return false;
    }

    const char *title = NULL;
    if (window) {
        title = SDL_GetWindowTitle(window);
    }

    void (^apply)(void) = ^{
        sc_macos_apply_dock_image(image, window);
        sc_macos_notify_meolaunch_icon(png_path, title, window);
    };

    if ([NSThread isMainThread]) {
        apply();
    } else {
        dispatch_sync(dispatch_get_main_queue(), apply);
    }

    free(png_path);
    return true;
}
