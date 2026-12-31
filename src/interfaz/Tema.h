//
//  Tema.h — paleta y utilidades visuales de TapePreserve
//
#import <Cocoa/Cocoa.h>

@interface Tema : NSObject

+ (NSColor *)colorHex:(unsigned int)hex;
+ (NSColor *)fondo;
+ (NSColor *)panel;
+ (NSColor *)panel2;
+ (NSColor *)borde;
+ (NSColor *)texto;
+ (NSColor *)atenuado;
+ (NSColor *)tenue;
+ (NSColor *)acento;
+ (NSColor *)acentoHover;
+ (NSColor *)acentoOscuro;
+ (NSColor *)bueno;
+ (NSColor *)violeta;
+ (NSColor *)aviso;
+ (NSColor *)peligro;
+ (NSColor *)pocillo;
+ (NSColor *)seleccion;

+ (NSFont *)fuenteTam:(CGFloat)sz;
+ (NSFont *)fuenteMediaTam:(CGFloat)sz;
+ (NSFont *)fuenteNegritaTam:(CGFloat)sz;
+ (NSFont *)monoTam:(CGFloat)sz;
+ (NSFont *)monoNegritaTam:(CGFloat)sz;

+ (NSTextField *)etiqueta:(NSString *)texto tam:(CGFloat)sz color:(NSColor *)color mono:(BOOL)mono;
+ (NSTextField *)micro:(NSString *)texto;
+ (NSButton *)boton:(NSString *)titulo accion:(SEL)sel objetivo:(id)obj;
+ (void)estiloBoton:(NSButton *)boton fondo:(NSColor *)fondo texto:(NSColor *)texto borde:(BOOL)borde;
+ (void)cambiarTitulo:(NSButton *)boton a:(NSString *)titulo colorTexto:(NSColor *)color;
+ (void)estiloPanel:(NSView *)vista fondo:(NSColor *)fondo borde:(BOOL)borde radio:(CGFloat)radio;

@end
