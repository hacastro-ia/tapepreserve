//
//  VistaPreviaView.h — monitor de vista previa (dibuja 640×360 BGRA)
//
#import <Cocoa/Cocoa.h>

@interface VistaPreviaView : NSView
{
    CGImageRef _imagen;
}
- (void)mostrarDatos:(NSData *)datos ancho:(int)ancho alto:(int)alto;
- (void)limpiar;
@end
