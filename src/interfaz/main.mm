//
//  main.mm — punto de entrada de TapePreserve
//
#import <Cocoa/Cocoa.h>
#import "interfaz/AppDelegate.h"

static AppDelegate *gDelegate = nil;

int main(int argc, const char *argv[])
{
    @autoreleasepool
    {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        gDelegate = [[AppDelegate alloc] init];
        [app setDelegate:gDelegate];
        [app run];
    }
    return 0;
}
