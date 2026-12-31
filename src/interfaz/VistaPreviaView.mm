//
//  VistaPreviaView.mm
//
#import "interfaz/VistaPreviaView.h"
#import "interfaz/Tema.h"

@implementation VistaPreviaView

- (instancetype)initWithFrame:(NSRect)frameRect
{
    self = [super initWithFrame:frameRect];
    if (self)
    {
        _imagen = NULL;
        [self setWantsLayer:YES];
        [Tema estiloPanel:self fondo:[Tema pocillo] borde:YES radio:10.0];
    }
    return self;
}

- (void)dealloc
{
    if (_imagen) { CGImageRelease(_imagen); _imagen = NULL; }
}

- (void)mostrarDatos:(NSData *)datos ancho:(int)ancho alto:(int)alto
{
    if (!datos || ancho <= 0 || alto <= 0) return;
    if ([datos length] < (NSUInteger)ancho * (NSUInteger)alto * 4) return;

    CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)datos);
    if (!prov) return;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGImageRef img = CGImageCreate((size_t)ancho, (size_t)alto, 8, 32, (size_t)ancho * 4, cs,
                                    kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst,
                                    prov, NULL, false, kCGRenderingIntentDefault);
    CGColorSpaceRelease(cs);
    CGDataProviderRelease(prov);
    if (!img) return;
    if (_imagen) CGImageRelease(_imagen);
    _imagen = img;
    [self setNeedsDisplay:YES];
}

- (void)limpiar
{
    if (_imagen) { CGImageRelease(_imagen); _imagen = NULL; }
    [self setNeedsDisplay:YES];
}

- (BOOL)isOpaque { return YES; }

- (void)drawRect:(NSRect)dirtyRect
{
    NSRect b = [self bounds];
    [[Tema pocillo] setFill];
    NSRectFill(b);

    if (_imagen)
    {
        CGFloat iw = (CGFloat)CGImageGetWidth(_imagen);
        CGFloat ih = (CGFloat)CGImageGetHeight(_imagen);
        CGFloat escala = MIN(b.size.width / iw, b.size.height / ih);
        CGFloat dw = iw * escala, dh = ih * escala;
        NSRect dst = NSMakeRect(NSMidX(b) - dw / 2.0, NSMidY(b) - dh / 2.0, dw, dh);
        CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
        CGContextSetInterpolationQuality(ctx, kCGInterpolationLow);
        CGContextDrawImage(ctx, dst, _imagen);
    }
    else
    {
        NSString *t = @"SIN SEÑAL";
        NSDictionary *attrs = @{
            NSFontAttributeName: [Tema monoTam:12.0],
            NSForegroundColorAttributeName: [Tema tenue]
        };
        NSSize sz = [t sizeWithAttributes:attrs];
        [t drawAtPoint:NSMakePoint(NSMidX(b) - sz.width / 2.0, NSMidY(b) - sz.height / 2.0)
         withAttributes:attrs];
    }
}

@end
