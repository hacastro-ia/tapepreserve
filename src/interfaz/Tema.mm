//
//  Tema.mm — paleta tomada de Video Lab (ui/theme.py) y FAULT (FAULT.html)
//
#import "interfaz/Tema.h"
#import <QuartzCore/QuartzCore.h>

@implementation Tema

+ (NSColor *)colorHex:(unsigned int)hex
{
    return [NSColor colorWithCalibratedRed:((hex >> 16) & 0xFF) / 255.0
                                     green:((hex >> 8) & 0xFF) / 255.0
                                      blue:(hex & 0xFF) / 255.0
                                     alpha:1.0];
}

+ (NSColor *)fondo        { return [Tema colorHex:0x111214]; }  // Video Lab BG
+ (NSColor *)panel        { return [Tema colorHex:0x191a1d]; }  // Video Lab PANEL
+ (NSColor *)panel2       { return [Tema colorHex:0x24262a]; }  // Video Lab CARD
+ (NSColor *)borde        { return [Tema colorHex:0x303236]; }  // Video Lab BORDER
+ (NSColor *)texto        { return [Tema colorHex:0xe8e9e6]; }  // Video Lab TEXT
+ (NSColor *)atenuado     { return [Tema colorHex:0xb5b6be]; }  // Video Lab MUTED
+ (NSColor *)tenue        { return [Tema colorHex:0x94969e]; }  // Video Lab FAINT
+ (NSColor *)acento       { return [Tema colorHex:0x39ff88]; }  // Video Lab / FAULT ACCENT
+ (NSColor *)acentoHover  { return [Tema colorHex:0x88ffb4]; }  // Video Lab ACCENT_HOVER
+ (NSColor *)acentoOscuro { return [Tema colorHex:0x163c2c]; }  // Video Lab ACCENT_DIM
+ (NSColor *)bueno        { return [Tema colorHex:0x49e2bb]; }  // Video Lab GOOD
+ (NSColor *)violeta      { return [Tema colorHex:0xb49aff]; }  // Video Lab VIOLET / FAULT accent2
+ (NSColor *)aviso        { return [Tema colorHex:0xffbf68]; }  // Video Lab WARN
+ (NSColor *)peligro      { return [Tema colorHex:0xff7887]; }  // Video Lab DANGER
+ (NSColor *)pocillo      { return [Tema colorHex:0x0b0b0c]; }  // FAULT monitor well
+ (NSColor *)seleccion    { return [Tema colorHex:0x1d4a36]; }

+ (NSFont *)fuenteTam:(CGFloat)sz        { return [NSFont systemFontOfSize:sz]; }
+ (NSFont *)fuenteMediaTam:(CGFloat)sz   { return [NSFont systemFontOfSize:sz weight:NSFontWeightMedium]; }
+ (NSFont *)fuenteNegritaTam:(CGFloat)sz { return [NSFont boldSystemFontOfSize:sz]; }

+ (NSFont *)monoTam:(CGFloat)sz
{
    NSFont *f = [NSFont fontWithName:@"Menlo" size:sz];
    if (!f) f = [NSFont monospacedDigitSystemFontOfSize:sz weight:NSFontWeightRegular];
    return f;
}

+ (NSFont *)monoNegritaTam:(CGFloat)sz
{
    NSFont *f = [NSFont fontWithName:@"Menlo-Bold" size:sz];
    if (!f) f = [NSFont monospacedDigitSystemFontOfSize:sz weight:NSFontWeightBold];
    return f;
}

+ (NSTextField *)etiqueta:(NSString *)texto tam:(CGFloat)sz color:(NSColor *)color mono:(BOOL)mono
{
    NSTextField *l = [NSTextField labelWithString:texto ?: @""];
    [l setFont:mono ? [Tema monoTam:sz] : [Tema fuenteTam:sz]];
    [l setTextColor:color];
    [l setSelectable:NO];
    [l setEditable:NO];
    [l setBordered:NO];
    [l setDrawsBackground:NO];
    [[l cell] setLineBreakMode:NSLineBreakByTruncatingTail];
    [[l cell] setWraps:NO];
    return l;
}

+ (NSTextField *)micro:(NSString *)texto
{
    // Etiqueta pequeña, en mayúsculas, como los rótulos de FAULT.
    return [Tema etiqueta:[texto uppercaseString] tam:9.0 color:[Tema tenue] mono:YES];
}

+ (NSButton *)boton:(NSString *)titulo accion:(SEL)sel objetivo:(id)obj
{
    NSButton *b = [NSButton buttonWithTitle:titulo target:obj action:sel];
    [b setBordered:NO];
    [b setFocusRingType:NSFocusRingTypeNone];
    [Tema estiloBoton:b fondo:[Tema panel2] texto:[Tema texto] borde:YES];
    return b;
}

+ (void)estiloBoton:(NSButton *)boton fondo:(NSColor *)fondo texto:(NSColor *)texto borde:(BOOL)borde
{
    NSString *titulo = [boton title] ?: @"";
    [boton setWantsLayer:YES];
    CALayer *capa = [boton layer];
    capa.backgroundColor = fondo.CGColor;
    capa.cornerRadius = 6.0;
    capa.borderWidth = borde ? 1.0 : 0.0;
    capa.borderColor = borde ? [Tema borde].CGColor : [[NSColor clearColor] CGColor];
    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.alignment = NSTextAlignmentCenter;
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{
        NSFontAttributeName: [Tema fuenteMediaTam:11.0],
        NSForegroundColorAttributeName: texto,
        NSParagraphStyleAttributeName: ps
    };
    [boton setBordered:NO];
    [boton setAttributedTitle:[[NSAttributedString alloc] initWithString:titulo attributes:attrs]];
    [boton setFocusRingType:NSFocusRingTypeNone];
}

+ (void)cambiarTitulo:(NSButton *)boton a:(NSString *)titulo colorTexto:(NSColor *)color
{
    // setTitle: limpia el título anterior; luego se reaplica el estilo.
    NSColor *fondo = boton.layer.backgroundColor
        ? [NSColor colorWithCGColor:boton.layer.backgroundColor] : [Tema panel2];
    BOOL conBorde = boton.layer.borderWidth > 0.5;
    [boton setTitle:titulo];
    [Tema estiloBoton:boton fondo:fondo texto:color borde:conBorde];
}

+ (void)estiloPanel:(NSView *)vista fondo:(NSColor *)fondo borde:(BOOL)borde radio:(CGFloat)radio
{
    [vista setWantsLayer:YES];
    CALayer *capa = [vista layer];
    capa.backgroundColor = fondo.CGColor;
    capa.cornerRadius = radio;
    capa.borderWidth = borde ? 1.0 : 0.0;
    capa.borderColor = borde ? [Tema borde].CGColor : [[NSColor clearColor] CGColor];
}

@end
