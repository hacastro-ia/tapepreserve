//
//  AppDelegate.mm — ventana principal de TapePreserve
//
//  Diseño deliberadamente sencillo y ligero para un Mac antiguo (High Sierra):
//    - una sola ventana, sin animaciones, sin blur/vibrancy, sin capas anidadas
//    - dos columnas: controles a la izquierda, monitor + LCD + escenas + registro
//    - paleta y tipografía de Video Lab / FAULT, con acento verde #39ff88
//    - la UI se refresca 5 veces por segundo; la captura corre en su propio hilo
//
#import "interfaz/AppDelegate.h"
#import "interfaz/Tema.h"
#import "interfaz/VistaPreviaView.h"

#include "nucleo/vista_previa.h"

#include <dispatch/dispatch.h>
#include <cstdio>
#include <string>
#include <vector>

static NSString *AStr(const std::string &s)
{
    NSString *r = [NSString stringWithUTF8String:s.c_str()];
    return r ?: @"";
}

static NSScrollView *CrearCajaTexto(NSTextView **outTV, CGFloat tamFuente)
{
    NSScrollView *sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
    [sv setHasVerticalScroller:YES];
    [sv setAutohidesScrollers:YES];
    [sv setBorderType:NSNoBorder];
    [sv setDrawsBackground:NO];

    NSTextView *tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
    [tv setEditable:NO];
    [tv setSelectable:YES];
    [tv setRichText:NO];
    [tv setDrawsBackground:YES];
    [tv setBackgroundColor:[Tema panel]];
    [tv setTextColor:[Tema texto]];
    [tv setFont:[Tema monoTam:tamFuente]];
    [tv setTextContainerInset:NSMakeSize(6, 6)];
    [tv setVerticallyResizable:YES];
    [tv setHorizontallyResizable:NO];
    [tv setAutoresizingMask:NSViewWidthSizable];
    [[tv textContainer] setWidthTracksTextView:YES];
    [tv setSelectedTextAttributes:@{
        NSBackgroundColorAttributeName: [Tema acentoOscuro],
        NSForegroundColorAttributeName: [Tema texto]
    }];
    [sv setDocumentView:tv];
    *outTV = tv;
    return sv;
}

@interface AppDelegate ()
- (void)configurarCallbackVista;
- (void)crearMenu;
- (void)crearInterfaz;
- (void)acomodar;
- (void)actualizarInterfaz;
- (void)temporizadorDispositivo;
- (void)consultarDispositivoAhora;
- (void)aplicarInfoDispositivo:(const tp::InfoDispositivo &)info ok:(BOOL)ok error:(const std::string &)error;
- (void)anexarRegistro:(NSString *)texto;
- (void)renderizarEscenas:(const std::vector<tp::Escena> &)escenas;
- (void)ponerBoton:(NSButton *)boton titulo:(NSString *)titulo fondo:(NSColor *)fondo texto:(NSColor *)texto borde:(BOOL)borde habilitado:(BOOL)habilitado;
- (void)establecerEstado:(NSString *)texto color:(NSColor *)color;
- (void)mostrarAlertaTitulo:(NSString *)titulo mensaje:(NSString *)mensaje;
- (void)accionAcercaDe:(id)sender;
- (void)accionCapturar:(id)sender;
- (void)accionElegirCarpeta:(id)sender;
- (void)accionCambiarFormato:(id)sender;
- (void)accionAbrirCarpeta:(id)sender;
- (void)accionRedividir:(id)sender;
- (void)accionTransporteBoton:(id)sender;
@end

@implementation AppDelegate

// ---------------------------------------------------------------------------
// Ciclo de vida
// ---------------------------------------------------------------------------
- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    _motor = new tp::Motor();
    _vistaPendiente = std::make_shared<std::atomic<bool>>(false);
    _carpetaDestino = [[NSHomeDirectory() stringByAppendingPathComponent:@"Movies"] stringByAppendingPathComponent:@"TapePreserve"];
    _formatoSeleccionado = 0;
    _consultando = NO;
    _actividadCaptura = nil;

    [self configurarCallbackVista];
    [self crearMenu];
    [self crearInterfaz];
    [_ventana makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    _temporizador = [NSTimer timerWithTimeInterval:0.2 target:self selector:@selector(actualizarInterfaz) userInfo:nil repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:_temporizador forMode:NSRunLoopCommonModes];

    _temporizadorDispositivo = [NSTimer timerWithTimeInterval:3.0 target:self selector:@selector(temporizadorDispositivo) userInfo:nil repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:_temporizadorDispositivo forMode:NSRunLoopCommonModes];

    [self consultarDispositivoAhora];
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    if (_temporizador) { [_temporizador invalidate]; _temporizador = nil; }
    if (_temporizadorDispositivo) { [_temporizadorDispositivo invalidate]; _temporizadorDispositivo = nil; }
    // No se borra _motor aquí: una consulta de cámara en segundo plano podría seguir usándolo.
    // El proceso termina justo después y el sistema libera la memoria. La captura en curso
    // (si la hubiera) deja su archivo .part recuperable.
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender { return YES; }

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender
{
    if (_motor && _motor->ocupado())
    {
        [self mostrarAlertaTitulo:@"Captura en curso"
                           mensaje:@"Detén la captura antes de salir de TapePreserve. Así el archivo maestro se cierra de forma segura."];
        return NSTerminateCancel;
    }
    return NSTerminateNow;
}

- (BOOL)windowShouldClose:(NSWindow *)sender
{
    if (_motor && _motor->ocupado())
    {
        [self mostrarAlertaTitulo:@"Captura en curso"
                           mensaje:@"Detén la captura antes de cerrar la aplicación. El archivo maestro se cerrará de forma segura cuando la detengas."];
        return NO;
    }
    return YES;
}

// El editor de texto del campo «Etiqueta» hereda colores oscuros legibles.
- (void)controlTextDidBeginEditing:(NSNotification *)obj
{
    NSTextView *editor = [obj.userInfo objectForKey:@"NSFieldEditor"];
    if (editor)
    {
        [editor setDrawsBackground:YES];
        [editor setBackgroundColor:[Tema panel2]];
        [editor setTextColor:[Tema texto]];
        [editor setInsertionPointColor:[Tema acento]];
    }
}

// ---------------------------------------------------------------------------
// Vista previa: puente entre el hilo de ffmpeg y la UI
// ---------------------------------------------------------------------------
- (void)configurarCallbackVista
{
    std::shared_ptr<std::atomic<bool>> pend = _vistaPendiente;
    AppDelegate *yo = self;   // el delegado vive lo que dura la aplicación
    _motor->set_callback_vista([pend, yo](const unsigned char *datos, size_t n)
    {
        bool esperado = false;
        if (!pend->compare_exchange_strong(esperado, true)) return;  // ya hay un fotograma esperando
        NSData *copia = [NSData dataWithBytes:datos length:(NSUInteger)n];
        dispatch_async(dispatch_get_main_queue(), ^{
            [yo->_vista mostrarDatos:copia ancho:640 alto:360];
            pend->store(false);
        });
    });
}

// ---------------------------------------------------------------------------
// Menú
// ---------------------------------------------------------------------------
- (void)crearMenu
{
    NSMenu *barra = [[NSMenu alloc] init];

    NSMenuItem *itemApp = [[NSMenuItem alloc] init];
    [barra addItem:itemApp];
    NSMenu *menuApp = [[NSMenu alloc] initWithTitle:@"TapePreserve"];
    [menuApp addItemWithTitle:@"Acerca de TapePreserve" action:@selector(accionAcercaDe:) keyEquivalent:@""];
    [[menuApp itemAtIndex:0] setTarget:self];
    [menuApp addItem:[NSMenuItem separatorItem]];
    [menuApp addItemWithTitle:@"Ocultar TapePreserve" action:@selector(hide:) keyEquivalent:@"h"];
    [menuApp addItem:[NSMenuItem separatorItem]];
    [menuApp addItemWithTitle:@"Salir de TapePreserve" action:@selector(terminate:) keyEquivalent:@"q"];
    [itemApp setSubmenu:menuApp];

    NSMenuItem *itemArchivo = [[NSMenuItem alloc] init];
    [barra addItem:itemArchivo];
    NSMenu *menuArchivo = [[NSMenu alloc] initWithTitle:@"Archivo"];
    NSMenuItem *i1 = [menuArchivo addItemWithTitle:@"Elegir carpeta de destino…" action:@selector(accionElegirCarpeta:) keyEquivalent:@"o"];
    [i1 setTarget:self];
    NSMenuItem *i2 = [menuArchivo addItemWithTitle:@"Abrir carpeta de la cinta" action:@selector(accionAbrirCarpeta:) keyEquivalent:@""];
    [i2 setTarget:self];
    NSMenuItem *i3 = [menuArchivo addItemWithTitle:@"Volver a dividir…" action:@selector(accionRedividir:) keyEquivalent:@""];
    [i3 setTarget:self];
    [menuArchivo addItem:[NSMenuItem separatorItem]];
    [menuArchivo addItemWithTitle:@"Cerrar ventana" action:@selector(performClose:) keyEquivalent:@"w"];
    [itemArchivo setSubmenu:menuArchivo];

    NSMenuItem *itemEdicion = [[NSMenuItem alloc] init];
    [barra addItem:itemEdicion];
    NSMenu *menuEdicion = [[NSMenu alloc] initWithTitle:@"Edición"];
    [menuEdicion addItemWithTitle:@"Cortar" action:@selector(cut:) keyEquivalent:@"x"];
    [menuEdicion addItemWithTitle:@"Copiar" action:@selector(copy:) keyEquivalent:@"c"];
    [menuEdicion addItemWithTitle:@"Pegar" action:@selector(paste:) keyEquivalent:@"v"];
    [menuEdicion addItemWithTitle:@"Seleccionar todo" action:@selector(selectAll:) keyEquivalent:@"a"];
    [itemEdicion setSubmenu:menuEdicion];

    [NSApp setMainMenu:barra];
}

// ---------------------------------------------------------------------------
// Interfaz
// ---------------------------------------------------------------------------
- (void)crearInterfaz
{
    NSRect frame = NSMakeRect(80, 80, 1180, 760);
    _ventana = [[NSWindow alloc] initWithContentRect:frame
                                           styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                      NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                             backing:NSBackingStoreBuffered
                                               defer:NO];
    [_ventana setTitle:@"TapePreserve"];
    [_ventana setMinSize:NSMakeSize(1000, 680)];
    [_ventana setBackgroundColor:[Tema fondo]];
    [_ventana setDelegate:self];
    [_ventana setReleasedWhenClosed:NO];
    [_ventana center];

    _contenido = [[NSView alloc] initWithFrame:frame];
    [_contenido setWantsLayer:YES];
    [[_contenido layer] setBackgroundColor:[[Tema fondo] CGColor]];
    [_ventana setContentView:_contenido];

    _lblTitulo = [Tema etiqueta:@"TAPEPRESERVE" tam:19 color:[Tema acento] mono:NO];
    [_lblTitulo setFont:[Tema fuenteNegritaTam:19]];
    [_contenido addSubview:_lblTitulo];

    _lblSubtitulo = [Tema etiqueta:@"CAPTURA Y PRESERVACIÓN · DV / DIGITAL8 / HDV" tam:9 color:[Tema tenue] mono:YES];
    [_contenido addSubview:_lblSubtitulo];

    _lblEstado = [Tema etiqueta:@"Listo." tam:11 color:[Tema atenuado] mono:NO];
    [[_lblEstado cell] setAlignment:NSTextAlignmentRight];
    [[_lblEstado cell] setLineBreakMode:NSLineBreakByTruncatingTail];
    [_contenido addSubview:_lblEstado];

    // ---- Panel CÁMARA (altura fija 132) ----
    _panelCamara = [[NSView alloc] initWithFrame:NSZeroRect];
    [Tema estiloPanel:_panelCamara fondo:[Tema panel] borde:YES radio:8.0];
    [_contenido addSubview:_panelCamara];

    NSTextField *microCam = [Tema micro:@"Cámara"];
    [microCam setFrame:NSMakeRect(12, 106, 276, 12)];
    [_panelCamara addSubview:microCam];

    _lblCamara = [Tema etiqueta:@"Buscando cámara…" tam:13 color:[Tema texto] mono:NO];
    [_lblCamara setFont:[Tema fuenteMediaTam:13]];
    [_lblCamara setFrame:NSMakeRect(12, 82, 276, 18)];
    [_panelCamara addSubview:_lblCamara];

    _lblFabricante = [Tema etiqueta:@"—" tam:10 color:[Tema atenuado] mono:NO];
    [_lblFabricante setFrame:NSMakeRect(12, 62, 276, 16)];
    [_panelCamara addSubview:_lblFabricante];

    _lblFormatoCam = [Tema etiqueta:@"Formato: —" tam:10 color:[Tema acento] mono:YES];
    [_lblFormatoCam setFrame:NSMakeRect(12, 38, 276, 16)];
    [_panelCamara addSubview:_lblFormatoCam];

    _lblEstadoCam = [Tema etiqueta:@"Desconectada" tam:10 color:[Tema tenue] mono:NO];
    [_lblEstadoCam setFrame:NSMakeRect(12, 16, 276, 16)];
    [_panelCamara addSubview:_lblEstadoCam];

    // ---- Panel TRANSPORTE (altura fija 104) ----
    _panelTransporte = [[NSView alloc] initWithFrame:NSZeroRect];
    [Tema estiloPanel:_panelTransporte fondo:[Tema panel] borde:YES radio:8.0];
    [_contenido addSubview:_panelTransporte];

    NSTextField *microTrans = [Tema micro:@"Transporte"];
    [microTrans setFrame:NSMakeRect(12, 82, 276, 12)];
    [_panelTransporte addSubview:microTrans];

    NSArray *titulosTrans = @[@"Rebobinar", @"Atrás", @"Parar", @"Pausa", @"Reproducir", @"Adelantar"];
    NSMutableArray *botonesTrans = [NSMutableArray array];
    for (int i = 0; i < 6; i++)
    {
        NSButton *b = [Tema boton:titulosTrans[i] accion:@selector(accionTransporteBoton:) objetivo:self];
        [b setTag:i];
        int fila = i / 3;
        int col = i % 3;
        CGFloat x = 12.0 + col * 94.0;
        CGFloat y = (fila == 0) ? 46.0 : 12.0;
        [b setFrame:NSMakeRect(x, y, 88.0, 28.0)];
        [_panelTransporte addSubview:b];
        [botonesTrans addObject:b];
    }
    _btnRebobinar = botonesTrans[0];
    _btnAtras = botonesTrans[1];
    _btnParar = botonesTrans[2];
    _btnPausa = botonesTrans[3];
    _btnReproducir = botonesTrans[4];
    _btnAdelantar = botonesTrans[5];

    // ---- Panel CINTA (altura variable) ----
    _panelCinta = [[NSView alloc] initWithFrame:NSZeroRect];
    [Tema estiloPanel:_panelCinta fondo:[Tema panel] borde:YES radio:8.0];
    [_contenido addSubview:_panelCinta];

    _lblTituloCinta = [Tema micro:@"Cinta"];
    [_panelCinta addSubview:_lblTituloCinta];

    _lblEtiquetaTitulo = [Tema micro:@"Etiqueta de la cinta"];
    [_panelCinta addSubview:_lblEtiquetaTitulo];

    _campoEtiqueta = [[NSTextField alloc] initWithFrame:NSZeroRect];
    [_campoEtiqueta setStringValue:@"Cinta"];
    [_campoEtiqueta setFont:[Tema fuenteTam:11]];
    [_campoEtiqueta setTextColor:[Tema texto]];
    [_campoEtiqueta setBackgroundColor:[Tema panel2]];
    [_campoEtiqueta setDrawsBackground:YES];
    [_campoEtiqueta setBordered:NO];
    [_campoEtiqueta setBezeled:NO];
    [_campoEtiqueta setFocusRingType:NSFocusRingTypeNone];
    [_campoEtiqueta setDelegate:self];
    [_panelCinta addSubview:_campoEtiqueta];

    _lblDestinoTitulo = [Tema micro:@"Carpeta de destino"];
    [_panelCinta addSubview:_lblDestinoTitulo];

    _lblCarpeta = [Tema etiqueta:_carpetaDestino tam:10 color:[Tema atenuado] mono:NO];
    [[_lblCarpeta cell] setLineBreakMode:NSLineBreakByTruncatingMiddle];
    [_lblCarpeta setToolTip:_carpetaDestino];
    [_panelCinta addSubview:_lblCarpeta];

    _btnElegirCarpeta = [Tema boton:@"Elegir…" accion:@selector(accionElegirCarpeta:) objetivo:self];
    [_panelCinta addSubview:_btnElegirCarpeta];

    _btnFormato = [Tema boton:@"Formato: Automático" accion:@selector(accionCambiarFormato:) objetivo:self];
    [_panelCinta addSubview:_btnFormato];

    _btnCapturar = [Tema boton:@"● CAPTURAR CINTA" accion:@selector(accionCapturar:) objetivo:self];
    [Tema estiloBoton:_btnCapturar fondo:[Tema acento] texto:[Tema fondo] borde:NO];
    [_panelCinta addSubview:_btnCapturar];

    _btnAbrirCarpeta = [Tema boton:@"Abrir carpeta" accion:@selector(accionAbrirCarpeta:) objetivo:self];
    [_panelCinta addSubview:_btnAbrirCarpeta];

    _btnRedividir = [Tema boton:@"Volver a dividir" accion:@selector(accionRedividir:) objetivo:self];
    [_panelCinta addSubview:_btnRedividir];

    // ---- Monitor de vista previa ----
    _vista = [[VistaPreviaView alloc] initWithFrame:NSZeroRect];
    [_contenido addSubview:_vista];

    // ---- Tira LCD (altura fija 54) ----
    _panelLcd = [[NSView alloc] initWithFrame:NSZeroRect];
    [Tema estiloPanel:_panelLcd fondo:[Tema pocillo] borde:YES radio:8.0];
    [_contenido addSubview:_panelLcd];

    NSArray *titulosLcd = @[@"TIMECODE", @"GRABACIÓN", @"DURACIÓN", @"TAMAÑO", @"LIBRE EN DISCO", @"ERRORES"];
    _lblTimecode = [Tema etiqueta:@"--:--:--:--" tam:14 color:[Tema acento] mono:YES];
    [_lblTimecode setFont:[Tema monoNegritaTam:14]];
    _lblFecha = [Tema etiqueta:@"—" tam:9 color:[Tema texto] mono:YES];
    _lblDuracion = [Tema etiqueta:@"00:00:00" tam:11 color:[Tema texto] mono:YES];
    _lblTamano = [Tema etiqueta:@"0 KB" tam:11 color:[Tema texto] mono:YES];
    _lblLibre = [Tema etiqueta:@"—" tam:11 color:[Tema texto] mono:YES];
    _lblErrores = [Tema etiqueta:@"0" tam:11 color:[Tema bueno] mono:YES];
    _lcdValores = @[_lblTimecode, _lblFecha, _lblDuracion, _lblTamano, _lblLibre, _lblErrores];

    NSMutableArray *micros = [NSMutableArray array];
    for (NSString *titulo in titulosLcd)
    {
        NSTextField *l = [Tema micro:titulo];
        [_panelLcd addSubview:l];
        [micros addObject:l];
    }
    _lcdTitulos = [micros copy];
    for (NSTextField *v in _lcdValores) [_panelLcd addSubview:v];

    // ---- Panel ESCENAS (altura fija 170) ----
    _panelEscenas = [[NSView alloc] initWithFrame:NSZeroRect];
    [Tema estiloPanel:_panelEscenas fondo:[Tema panel] borde:YES radio:8.0];
    [_contenido addSubview:_panelEscenas];

    NSTextField *microEsc = [Tema micro:@"Escenas"];
    [microEsc setFrame:NSMakeRect(12, 148, 200, 12)];
    [_panelEscenas addSubview:microEsc];

    _scrollEscenas = CrearCajaTexto(&_vistaEscenas, 10.0);
    [_panelEscenas addSubview:_scrollEscenas];
    [_vistaEscenas setString:@"Sin escenas todavía."];

    // ---- Panel REGISTRO (altura fija 96) ----
    _panelRegistro = [[NSView alloc] initWithFrame:NSZeroRect];
    [Tema estiloPanel:_panelRegistro fondo:[Tema panel] borde:YES radio:8.0];
    [_contenido addSubview:_panelRegistro];

    NSTextField *microReg = [Tema micro:@"Registro"];
    [microReg setFrame:NSMakeRect(12, 76, 200, 12)];
    [_panelRegistro addSubview:microReg];

    _scrollRegistro = CrearCajaTexto(&_vistaRegistro, 10.0);
    [_panelRegistro addSubview:_scrollRegistro];
    [_vistaRegistro setString:@"Listo.\n"];

    [self acomodar];
}

- (void)acomodar
{
    if (!_contenido) return;
    NSRect b = [_contenido bounds];
    const CGFloat W = b.size.width, H = b.size.height;
    const CGFloat margen = 16.0, topH = 54.0, colIzq = 300.0, sep = 12.0;
    const CGFloat yTop = H - topH - margen;
    CGFloat alturaTotal = yTop - margen;
    if (alturaTotal < 400.0) alturaTotal = 400.0;

    [_lblTitulo setFrame:NSMakeRect(margen, H - 38.0, 190.0, 24.0)];
    [_lblSubtitulo setFrame:NSMakeRect(margen + 170.0, H - 34.0, 330.0, 14.0)];
    [_lblEstado setFrame:NSMakeRect(margen + 510.0, H - 38.0, W - (margen + 510.0) - margen, 20.0)];

    // Columna izquierda
    const CGFloat hCam = 132.0, hTrans = 104.0;
    CGFloat hCinta = alturaTotal - hCam - 10.0 - hTrans - 10.0;
    if (hCinta < 250.0) hCinta = 250.0;
    const CGFloat yCam = yTop - hCam;
    const CGFloat yTrans = yCam - 10.0 - hTrans;
    [_panelCamara setFrame:NSMakeRect(margen, yCam, colIzq, hCam)];
    [_panelTransporte setFrame:NSMakeRect(margen, yTrans, colIzq, hTrans)];
    [_panelCinta setFrame:NSMakeRect(margen, margen, colIzq, hCinta)];

    [_lblTituloCinta setFrame:NSMakeRect(12, hCinta - 24.0, 276, 12)];
    [_lblEtiquetaTitulo setFrame:NSMakeRect(12, hCinta - 46.0, 276, 12)];
    [_campoEtiqueta setFrame:NSMakeRect(12, hCinta - 72.0, 276, 24)];
    [_lblDestinoTitulo setFrame:NSMakeRect(12, hCinta - 96.0, 276, 12)];
    [_lblCarpeta setFrame:NSMakeRect(12, hCinta - 118.0, 190, 18)];
    [_btnElegirCarpeta setFrame:NSMakeRect(208, hCinta - 122.0, 80, 26)];
    [_btnFormato setFrame:NSMakeRect(12, hCinta - 158.0, 276, 28)];
    [_btnAbrirCarpeta setFrame:NSMakeRect(12, 12, 134, 28)];
    [_btnRedividir setFrame:NSMakeRect(154, 12, 134, 28)];
    [_btnCapturar setFrame:NSMakeRect(12, 48, 276, 42)];

    // Columna derecha
    const CGFloat xDer = margen + colIzq + sep;
    const CGFloat wDer = W - xDer - margen;
    const CGFloat hReg = 96.0, hEsc = 170.0, hLcd = 54.0, gap = 8.0;
    const CGFloat yReg = margen;
    const CGFloat yEsc = yReg + hReg + gap;
    const CGFloat yLcd = yEsc + hEsc + gap;
    const CGFloat yPrev = yLcd + hLcd + gap;
    CGFloat hPrev = yTop - yPrev;

    [_vista setFrame:NSMakeRect(xDer, yPrev, wDer, hPrev)];
    [_panelLcd setFrame:NSMakeRect(xDer, yLcd, wDer, hLcd)];
    [_panelEscenas setFrame:NSMakeRect(xDer, yEsc, wDer, hEsc)];
    [_panelRegistro setFrame:NSMakeRect(xDer, yReg, wDer, hReg)];
    [_scrollEscenas setFrame:NSMakeRect(8, 8, wDer - 16.0, hEsc - 32.0)];
    [_scrollRegistro setFrame:NSMakeRect(8, 8, wDer - 16.0, hReg - 32.0)];

    const CGFloat anchoBloque = (wDer - 24.0) / 6.0;
    for (NSUInteger i = 0; i < [_lcdTitulos count]; i++)
    {
        NSTextField *t = [_lcdTitulos objectAtIndex:i];
        NSTextField *v = [_lcdValores objectAtIndex:i];
        [t setFrame:NSMakeRect(12.0 + i * anchoBloque, 32.0, anchoBloque - 4.0, 12.0)];
        [v setFrame:NSMakeRect(12.0 + i * anchoBloque, 10.0, anchoBloque - 4.0, 18.0)];
    }
}

- (void)windowDidResize:(NSNotification *)notification
{
    [self acomodar];
}

// ---------------------------------------------------------------------------
// Estado de la interfaz
// ---------------------------------------------------------------------------
- (void)establecerEstado:(NSString *)texto color:(NSColor *)color
{
    [_lblEstado setStringValue:texto ?: @""];
    [_lblEstado setTextColor:color];
    [_lblEstado setToolTip:texto];
}

- (void)ponerBoton:(NSButton *)boton titulo:(NSString *)titulo fondo:(NSColor *)fondo
              texto:(NSColor *)texto borde:(BOOL)borde habilitado:(BOOL)habilitado
{
    [boton setTitle:titulo];
    [Tema estiloBoton:boton fondo:fondo texto:texto borde:borde];
    [boton setEnabled:habilitado];
    [boton setAlphaValue:habilitado ? 1.0 : 0.45];
}

- (void)mostrarAlertaTitulo:(NSString *)titulo mensaje:(NSString *)mensaje
{
    NSAlert *a = [[NSAlert alloc] init];
    [a setMessageText:titulo ?: @"TapePreserve"];
    [a setInformativeText:mensaje ?: @""];
    [a addButtonWithTitle:@"Aceptar"];
    [a runModal];
}

- (void)anexarRegistro:(NSString *)texto
{
    if (!texto.length) return;
    NSTextStorage *ts = [_vistaRegistro textStorage];
    NSDictionary *attrs = @{
        NSFontAttributeName: [Tema monoTam:10.0],
        NSForegroundColorAttributeName: [Tema atenuado]
    };
    [ts appendAttributedString:[[NSAttributedString alloc] initWithString:texto attributes:attrs]];
    [_vistaRegistro scrollRangeToVisible:NSMakeRange([[ts string] length], 0)];
}

- (void)renderizarEscenas:(const std::vector<tp::Escena> &)escenas
{
    if (escenas.empty())
    {
        [_vistaEscenas setString:@"Sin escenas todavía."];
        return;
    }
    std::string t;
    t += " #  ARCHIVO                          FECHA/HORA GRABACIÓN   DURACIÓN   TAMAÑO        CAUSA DEL CORTE\n";
    t += "--- -------------------------------- ---------------------- ---------- ------------- ----------------------------\n";
    char buf[1024];
    for (size_t i = 0; i < escenas.size(); i++)
    {
        const tp::Escena &e = escenas[i];
        const std::string fecha = e.fecha_hora_grabacion.empty() ? "—" : e.fecha_hora_grabacion;
        snprintf(buf, sizeof(buf), "%2d %-32s %-22s %8.1f s %12s  %s\n",
                 e.numero, e.archivo.c_str(), fecha.c_str(), e.duracion_s,
                 tp::humanSize(e.bytes).c_str(), tp::causaCorteHumana(e.causa_corte).c_str());
        t += buf;
    }
    [_vistaEscenas setString:AStr(t)];
    [_vistaEscenas scrollRangeToVisible:NSMakeRange(0, 0)];
}

// ---------------------------------------------------------------------------
// Consulta de cámara (en segundo plano para no congelar la UI)
// ---------------------------------------------------------------------------
- (void)consultarDispositivoAhora
{
    if (_consultando || !_motor) return;
    if (_motor->ocupado()) return;
    _consultando = YES;
    __weak AppDelegate *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        AppDelegate *s = weakSelf;
        if (!s) return;
        tp::InfoDispositivo info;
        std::string err;
        bool ok = s->_motor->consultar_dispositivo(0, &info, &err);
        dispatch_async(dispatch_get_main_queue(), ^{
            AppDelegate *s2 = weakSelf;
            if (!s2) return;
            s2->_consultando = NO;
            [s2 aplicarInfoDispositivo:info ok:ok error:err];
        });
    });
}

- (void)temporizadorDispositivo
{
    if (_motor && !_motor->ocupado() && !_consultando)
        [self consultarDispositivoAhora];
}

- (void)aplicarInfoDispositivo:(const tp::InfoDispositivo &)info ok:(BOOL)ok error:(const std::string &)error
{
    // Si mientras tanto empezó una captura, no pisar el estado de la cámara.
    if (_motor && _motor->ocupado()) return;

    if (!ok)
    {
        [_lblCamara setStringValue:@"Sin cámara"];
        [_lblFabricante setStringValue:@"Conecta la cámara FireWire y enciéndela en modo VTR/PLAY"];
        [_lblFormatoCam setStringValue:@"Formato: —"];
        [_lblFormatoCam setTextColor:[Tema tenue]];
        [_lblEstadoCam setStringValue:@"Desconectada"];
        [_lblEstadoCam setTextColor:[Tema tenue]];
        return;
    }

    [_lblCamara setStringValue:AStr(info.nombre)];
    [_lblFabricante setStringValue:[NSString stringWithFormat:@"%@ · 0x%016llX",
                                      AStr(info.fabricante), (unsigned long long)info.guid]];

    NSString *fmt;
    if (info.formato_actual == tp::FORMATO_DV) fmt = @"Formato: DV / Digital8";
    else if (info.formato_actual == tp::FORMATO_HDV) fmt = @"Formato: HDV";
    else fmt = [NSString stringWithFormat:@"Formato: %@", AStr(info.formato_capacidad)];
    [_lblFormatoCam setStringValue:fmt];
    [_lblFormatoCam setTextColor:[Tema acento]];

    if (info.info_ok)
    {
        [_lblEstadoCam setStringValue:[NSString stringWithFormat:@"%@ · TC %@",
                                        AStr(info.estado_transporte), AStr(info.timecode)]];
        [_lblEstadoCam setTextColor:[Tema bueno]];
    }
    else
    {
        [_lblEstadoCam setStringValue:AStr(info.detalle.empty() ? "Cámara presente pero ocupada" : info.detalle)];
        [_lblEstadoCam setTextColor:[Tema aviso]];
    }
}

// ---------------------------------------------------------------------------
// Bucle de actualización de la UI (5 Hz)
// ---------------------------------------------------------------------------
- (void)actualizarInterfaz
{
    if (!_motor) return;
    tp::EstadoMotor e = _motor->estado();

    // Registro incremental
    if (e.registro.size() < _ultimoRegistro.size() ||
        e.registro.compare(0, _ultimoRegistro.size(), _ultimoRegistro) != 0)
    {
        _ultimoRegistro.clear();
        [_vistaRegistro setString:@""];
    }
    if (e.registro.size() > _ultimoRegistro.size())
    {
        std::string delta = e.registro.substr(_ultimoRegistro.size());
        _ultimoRegistro = e.registro;
        [self anexarRegistro:AStr(delta)];
    }

    // Tira LCD
    [_lblTimecode setStringValue:(e.timecode.empty() ? @"--:--:--:--" : AStr(e.timecode))];
    [_lblFecha setStringValue:(e.fecha_hora.empty() ? @"—" : AStr(e.fecha_hora))];
    [_lblDuracion setStringValue:AStr(tp::duracionHMS(e.duracion_s))];
    [_lblTamano setStringValue:AStr(tp::humanSize(e.bytes))];
    [_lblLibre setStringValue:(e.libre_ok ? AStr(tp::humanSize(e.libre_bytes)) : @"—")];
    const uint64_t errs = (e.formato == tp::FORMATO_HDV) ? e.cc_errors : (e.dropped + e.wrong_mode);
    [_lblErrores setStringValue:[NSString stringWithFormat:@"%llu", (unsigned long long)errs]];
    [_lblErrores setTextColor:(errs > 0 ? [Tema aviso] : [Tema bueno])];

    const BOOL capturando = (e.fase == "capturando");
    const BOOL procesando = (e.fase == "procesando");

    if (_actividadCaptura && !_motor->ocupado() && (e.fase == "terminado" || e.fase == "error"))
    {
        [[NSProcessInfo processInfo] endActivity:_actividadCaptura];
        _actividadCaptura = nil;
    }

    if (capturando)
    {
        [self ponerBoton:_btnCapturar titulo:@"■ DETENER CAPTURA" fondo:[Tema peligro] texto:[Tema fondo] borde:NO habilitado:YES];
        [self ponerBoton:_btnPausa titulo:(e.pausado ? @"Reanudar" : @"Pausa") fondo:[Tema panel2] texto:[Tema texto] borde:YES habilitado:YES];
        [_btnRebobinar setEnabled:NO]; [_btnRebobinar setAlphaValue:0.45];
        [_btnAtras setEnabled:NO]; [_btnAtras setAlphaValue:0.45];
        [_btnParar setEnabled:NO]; [_btnParar setAlphaValue:0.45];
        [_btnReproducir setEnabled:NO]; [_btnReproducir setAlphaValue:0.45];
        [_btnAdelantar setEnabled:NO]; [_btnAdelantar setAlphaValue:0.45];
        [_btnElegirCarpeta setEnabled:NO]; [_btnElegirCarpeta setAlphaValue:0.45];
        [_btnFormato setEnabled:NO]; [_btnFormato setAlphaValue:0.45];
        [_btnRedividir setEnabled:NO]; [_btnRedividir setAlphaValue:0.45];
        [_campoEtiqueta setEnabled:NO];
        [_btnAbrirCarpeta setEnabled:YES]; [_btnAbrirCarpeta setAlphaValue:1.0];
    }
    else if (procesando)
    {
        [self ponerBoton:_btnCapturar titulo:@"PROCESANDO…" fondo:[Tema panel2] texto:[Tema tenue] borde:YES habilitado:NO];
        NSArray *trans = @[_btnRebobinar, _btnAtras, _btnParar, _btnPausa, _btnReproducir, _btnAdelantar];
        for (NSButton *b in trans) { [b setEnabled:NO]; [b setAlphaValue:0.45]; }
        [_btnElegirCarpeta setEnabled:NO]; [_btnElegirCarpeta setAlphaValue:0.45];
        [_btnFormato setEnabled:NO]; [_btnFormato setAlphaValue:0.45];
        [_btnRedividir setEnabled:NO]; [_btnRedividir setAlphaValue:0.45];
        [_campoEtiqueta setEnabled:NO];
        [_btnAbrirCarpeta setEnabled:YES]; [_btnAbrirCarpeta setAlphaValue:1.0];
    }
    else
    {
        [self ponerBoton:_btnCapturar titulo:@"● CAPTURAR CINTA" fondo:[Tema acento] texto:[Tema fondo] borde:NO habilitado:YES];
        [self ponerBoton:_btnPausa titulo:@"Pausa" fondo:[Tema panel2] texto:[Tema texto] borde:YES habilitado:YES];
        NSArray *trans = @[_btnRebobinar, _btnAtras, _btnParar, _btnReproducir, _btnAdelantar];
        for (NSButton *b in trans) { [b setEnabled:YES]; [b setAlphaValue:1.0]; }
        [_btnElegirCarpeta setEnabled:YES]; [_btnElegirCarpeta setAlphaValue:1.0];
        [_btnFormato setEnabled:YES]; [_btnFormato setAlphaValue:1.0];
        [_btnRedividir setEnabled:YES]; [_btnRedividir setAlphaValue:1.0];
        [_campoEtiqueta setEnabled:YES];
        [_btnAbrirCarpeta setEnabled:YES]; [_btnAbrirCarpeta setAlphaValue:1.0];
    }

    // Estado superior
    NSString *estadoTxt = @"Listo.";
    NSColor *estadoCol = [Tema atenuado];
    if (capturando)
    {
        estadoTxt = e.pausado ? @"Captura en pausa" : [NSString stringWithFormat:@"Capturando… %.1f MB/s", e.velocidad_mb_s];
        estadoCol = e.pausado ? [Tema aviso] : [Tema acento];
    }
    else if (procesando)
    {
        estadoTxt = @"Procesando escenas e informe…";
        estadoCol = [Tema aviso];
    }
    else if (e.fase == "error")
    {
        estadoTxt = [NSString stringWithFormat:@"ERROR: %@", AStr(e.mensaje)];
        estadoCol = [Tema peligro];
    }
    else if (e.fase == "terminado")
    {
        estadoTxt = @"Listo: captura y división terminadas.";
        estadoCol = [Tema bueno];
    }
    [self establecerEstado:estadoTxt color:estadoCol];

    if (e.fase == "error" && _ultimaFase != "error" && !e.mensaje.empty())
        [self mostrarAlertaTitulo:@"TapePreserve" mensaje:AStr(e.mensaje)];
    _ultimaFase = e.fase;

    // Escenas
    std::string firma = std::to_string(e.escenas.size()) + "|" + e.ruta_informe_txt + "|" + e.resumen;
    if (firma != _firmaEscenas)
    {
        _firmaEscenas = firma;
        [self renderizarEscenas:e.escenas];
    }
}

// ---------------------------------------------------------------------------
// Acciones
// ---------------------------------------------------------------------------
- (void)accionAcercaDe:(id)sender
{
    [self mostrarAlertaTitulo:@"TapePreserve"
                       mensaje:@"Captura y preservación de cintas MiniDV, Digital8 y HDV por FireWire.\n\n"
                               @"El flujo se guarda tal como sale de la cámara, sin recomprimir ni transcodificar.\n\n"
                               @"Usa AVCVideoServices de Apple (FireWire SDK 26) y código de tapecap (MIT). "
                               @"Consulta LICENCIAS.md y third_party/AVCVideoServices/NOTICE.md."];
}

- (void)accionCapturar:(id)sender
{
    if (!_motor) return;
    if (_motor->ocupado())
    {
        tp::EstadoMotor e = _motor->estado();
        if (e.fase == "capturando")
        {
            _motor->detener_captura();
            [self establecerEstado:@"Deteniendo captura y cerrando archivo…" color:[Tema aviso]];
        }
        return;
    }
    if (_consultando)
    {
        [self establecerEstado:@"Detectando cámara… espera un momento." color:[Tema aviso]];
        return;
    }

    NSString *etiqueta = [_campoEtiqueta.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (etiqueta.length == 0) etiqueta = @"Cinta";

    std::string errDir;
    if (!tp::crearDirectorios(std::string([_carpetaDestino UTF8String]), &errDir))
    {
        [self mostrarAlertaTitulo:@"No se pudo crear la carpeta" mensaje:AStr(errDir)];
        return;
    }

    tp::OpcionesMotor op;
    op.guid = 0;
    op.formato = (tp::Formato)_formatoSeleccionado;  // 0 AUTO, 1 DV, 2 HDV
    op.etiqueta = std::string([etiqueta UTF8String]);
    op.destino = std::string([_carpetaDestino UTF8String]);
    op.duracion_max_s = 0;     // cinta completa hasta pulsar Detener
    op.eot_timeout_ms = 0;     // no cortar por silencio (líder en blanco)
    op.control = true;
    op.vista_previa = true;
    op.ruta_ffmpeg = tp::VistaPrevia::buscarFfmpeg();
    op.division = tp::OpcionesDivision();

    _ultimoRegistro.clear();
    _firmaEscenas.clear();
    [_vistaRegistro setString:@""];
    [_vistaEscenas setString:@"Capturando…"];
    [_vista limpiar];
    _vistaPendiente->store(false);

    std::string err;
    if (!_motor->iniciar_captura(op, &err))
    {
        [self mostrarAlertaTitulo:@"No se pudo iniciar la captura" mensaje:AStr(err)];
        return;
    }
    // Evitar App Nap y la suspensión del equipo mientras dure la captura.
    if (!_actividadCaptura)
    {
        _actividadCaptura = [[NSProcessInfo processInfo]
            beginActivityWithOptions:(NSActivityLatencyCritical | NSActivityIdleSystemSleepDisabled | NSActivityIdleDisplaySleepDisabled)
                              reason:@"Captura de cinta DV/HDV por FireWire"];
    }
    [self establecerEstado:@"Capturando…" color:[Tema acento]];
}

- (void)accionElegirCarpeta:(id)sender
{
    if (_motor && _motor->ocupado()) return;
    NSOpenPanel *p = [NSOpenPanel openPanel];
    [p setCanChooseFiles:NO];
    [p setCanChooseDirectories:YES];
    [p setAllowsMultipleSelection:NO];
    [p setCanCreateDirectories:YES];
    [p setPrompt:@"Elegir"];
    [p setMessage:@"Elige la carpeta donde se guardarán los maestros, las escenas y los informes"];
    if ([p runModal] == NSModalResponseOK && [p URL])
    {
        _carpetaDestino = [[[p URL] path] copy];
        [_lblCarpeta setStringValue:_carpetaDestino];
        [_lblCarpeta setToolTip:_carpetaDestino];
    }
}

- (void)accionCambiarFormato:(id)sender
{
    if (_motor && _motor->ocupado()) return;
    _formatoSeleccionado = (_formatoSeleccionado + 1) % 3;
    NSString *t = (_formatoSeleccionado == 0) ? @"Formato: Automático"
                 : (_formatoSeleccionado == 1) ? @"Formato: DV / Digital8"
                 : @"Formato: HDV";
    [Tema cambiarTitulo:_btnFormato a:t colorTexto:[Tema texto]];
}

- (void)accionAbrirCarpeta:(id)sender
{
    std::string ruta;
    if (_motor)
    {
        tp::EstadoMotor e = _motor->estado();
        if (!e.carpeta_cinta.empty()) ruta = e.carpeta_cinta;
    }
    if (ruta.empty()) ruta = std::string([_carpetaDestino UTF8String]);
    if (!tp::existeDirectorio(ruta))
    {
        [self establecerEstado:@"La carpeta todavía no existe." color:[Tema aviso]];
        return;
    }
    [[NSWorkspace sharedWorkspace] openFile:AStr(ruta)];
}

- (void)accionRedividir:(id)sender
{
    if (!_motor || _motor->ocupado()) return;
    if (_consultando)
    {
        [self establecerEstado:@"Detectando cámara… espera un momento." color:[Tema aviso]];
        return;
    }

    tp::EstadoMotor e = _motor->estado();
    std::string maestro = e.ruta_maestro;
    std::string carpeta = e.carpeta_cinta;
    tp::Formato formato = e.formato;

    if (maestro.empty() || !tp::existeArchivo(maestro))
    {
        NSOpenPanel *p = [NSOpenPanel openPanel];
        [p setCanChooseFiles:YES];
        [p setCanChooseDirectories:NO];
        [p setAllowsMultipleSelection:NO];
        [p setAllowedFileTypes:@[@"dv", @"m2t", @"ts"]];
        [p setPrompt:@"Elegir maestro"];
        [p setMessage:@"Elige un archivo maestro (.dv, .m2t o .ts) para volver a dividirlo en escenas"];
        if ([p runModal] != NSModalResponseOK || ![p URL]) return;
        maestro = std::string([[[p URL] path] UTF8String]);
        formato = tp::formatoPorExtension(maestro);
        if (formato == tp::FORMATO_AUTO)
        {
            [self mostrarAlertaTitulo:@"Formato no reconocido"
                               mensaje:@"El archivo debe terminar en .dv, .m2t o .ts para saber si es DV o HDV."];
            return;
        }
        std::string dir = tp::dirnameDe(maestro);
        carpeta = (tp::basenameDe(dir) == "maestro") ? tp::dirnameDe(dir) : dir;
    }
    if (carpeta.empty()) carpeta = tp::dirnameDe(maestro);

    std::string err;
    if (!_motor->iniciar_redivision(maestro, formato, carpeta, tp::OpcionesDivision(), &err))
    {
        [self mostrarAlertaTitulo:@"No se pudo volver a dividir" mensaje:AStr(err)];
        return;
    }
    _ultimoRegistro.clear();
    _firmaEscenas.clear();
    [_vistaRegistro setString:@""];
    [_vistaEscenas setString:@"Procesando…"];
    [self establecerEstado:@"Procesando escenas e informe…" color:[Tema aviso]];
}

- (void)accionTransporteBoton:(id)sender
{
    if (!_motor) return;
    if (_consultando)
    {
        [self establecerEstado:@"Detectando cámara… espera un momento." color:[Tema aviso]];
        return;
    }
    const NSInteger tag = [(NSView *)sender tag];

    tp::EstadoMotor e = _motor->estado();
    if (e.fase == "capturando")
    {
        if (tag == 3)  // Pausa / Reanudar
        {
            if (e.pausado) _motor->reanudar(); else _motor->pausar();
        }
        else
        {
            [self establecerEstado:@"Durante la captura usa Pausa o Detener." color:[Tema aviso]];
        }
        return;
    }
    if (_motor->ocupado()) return;

    const char *comandos[] = { "rebobinar", "atras", "parar", "pausa", "play", "adelantar" };
    const char *nombres[]  = { "Rebobinar", "Atrás", "Parar", "Pausa", "Reproducir", "Adelantar" };
    if (tag < 0 || tag > 5) return;

    std::string err;
    if (_motor->comando_transporte(comandos[tag], 0, &err))
    {
        [self establecerEstado:[NSString stringWithFormat:@"Comando «%@» enviado.", AStr(nombres[tag])] color:[Tema atenuado]];
        [self performSelector:@selector(consultarDispositivoAhora) withObject:nil afterDelay:1.2];
    }
    else
    {
        [self establecerEstado:[NSString stringWithFormat:@"No se pudo: %@", AStr(err)] color:[Tema peligro]];
    }
}

@end
