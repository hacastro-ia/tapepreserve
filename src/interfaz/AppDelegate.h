//
//  AppDelegate.h — ventana principal de TapePreserve (AppKit, Objective-C++)
//
#import <Cocoa/Cocoa.h>

#include <atomic>
#include <memory>
#include <string>

#include "nucleo/motor.h"

@class VistaPreviaView;

@interface AppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTextFieldDelegate>
{
    tp::Motor *_motor;
    std::shared_ptr<std::atomic<bool>> _vistaPendiente;
    std::string _ultimoRegistro;
    std::string _ultimaFase;
    std::string _firmaEscenas;
    BOOL _consultando;

    NSWindow *_ventana;
    NSView *_contenido;
    NSView *_panelCamara;
    NSView *_panelTransporte;
    NSView *_panelCinta;
    NSView *_panelLcd;
    NSView *_panelEscenas;
    NSView *_panelRegistro;
    VistaPreviaView *_vista;

    NSScrollView *_scrollEscenas;
    NSScrollView *_scrollRegistro;
    NSTextView *_vistaEscenas;
    NSTextView *_vistaRegistro;

    NSTextField *_lblTitulo;
    NSTextField *_lblSubtitulo;
    NSTextField *_lblEstado;

    NSTextField *_lblCamara;
    NSTextField *_lblFabricante;
    NSTextField *_lblFormatoCam;
    NSTextField *_lblEstadoCam;

    NSArray *_lcdTitulos;
    NSArray *_lcdValores;
    NSTextField *_lblTimecode;
    NSTextField *_lblFecha;
    NSTextField *_lblDuracion;
    NSTextField *_lblTamano;
    NSTextField *_lblLibre;
    NSTextField *_lblErrores;

    NSTextField *_lblTituloCinta;
    NSTextField *_lblEtiquetaTitulo;
    NSTextField *_lblDestinoTitulo;
    NSTextField *_lblCarpeta;
    NSTextField *_campoEtiqueta;

    NSButton *_btnCapturar;
    NSButton *_btnElegirCarpeta;
    NSButton *_btnFormato;
    NSButton *_btnRedividir;
    NSButton *_btnAbrirCarpeta;
    NSButton *_btnRebobinar;
    NSButton *_btnAtras;
    NSButton *_btnParar;
    NSButton *_btnPausa;
    NSButton *_btnReproducir;
    NSButton *_btnAdelantar;

    NSTimer *_temporizador;
    NSTimer *_temporizadorDispositivo;

    NSString *_carpetaDestino;
    id _actividadCaptura;       // NSProcessInfo activity mientras se captura
    int _formatoSeleccionado;   // 0 automático, 1 DV, 2 HDV
}
@end
