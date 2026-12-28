# 🚀 Switube v0.2.6 — Optimización de Fallback HLS Paralelo y Mantener Pantalla Encendida con Letras

Esta actualización **v0.2.6** restaura la protección para **leer letras sin que se apague la pantalla** (con opción configurable en *Ajustes → Pantalla y Batería*), optimiza el **fallback HLS (`itag 234`)** con descarga paralela y salto directo ante `HTTP 403`, y reduce peticiones redundantes al iniciar la reproducción.

---

## ✨ Novedades de la Versión 0.2.6

### 🎤 Pantalla Encendida al Leer Letras (`ScreenOffManager` + `NowPlayingTab` + `Ajustes`)
- **Keep-awake automático en *En reproducción*:** Heartbeat desde `NowPlayingTab::draw()` hacia `ScreenOffManager::notifyLyricsVisibleFrame()` mientras hay letra visible (sincronizada o plana) y la pista está reproduciéndose; al cambiar a otra pestaña, pausar o reproducir una pista sin letra, el temporizador automático vuelve a correr con normalidad.
- **Nuevo toggle en *Ajustes → Pantalla y Batería*:** *«Mantener pantalla encendida con letras»* (`Activado` / `Desactivado`, con `i18n` ES/EN), persistido en `/config/Switube/screen_settings.json` como `keepAwakeLyrics` (por defecto `true`). El botón manual de la luna (AOD) en el `MiniPlayer` sigue disponible en todo momento.

### ⚡ Optimizaciones de Streaming y Descargas HLS
- **Salto directo a HLS en `HTTP 403` (`DownloadManager`):** Si tanto `Range:` como `&range=` reciben `HTTP 403` y ya existe `hlsManifestUrl`, salta directo al fallback HLS sin esperar rotaciones innecesarias a `IOS`/`ANDROID_VR` ni 5 reintentos (`~6–8 s` menos en descargas con corte).
- **Descarga paralela de segmentos HLS (3 workers):** Usa `launchWorkerWithStack(..., 256 KiB)` con `CURL*` Keep-Alive por worker, respeto a `isAppShuttingDown()`, actualización EMA de velocidad/progreso cada `350 ms` y ensamblado ordenado en `.aac`.
- **Reutilización de `hlsManifestUrl` (`YtEngine`):** Cachea `cachedStream_` para evitar un segundo `POST /player` al pasar a HLS (`~0.5 s` menos) y corrige el log a `aac-hls` en modo HLS.
- **Caché sincronizada de `visitorData` (`YtMusicClient`):** Añade `gVisitorFetchMutex` en `ensureVisitorData()` para evitar dos peticiones simultáneas a `sw.js_data` en el arranque.

---

# 🚀 Switube v0.2.5 — Descargas Rápidas con Velocidad en Vivo, Siguiente en Radio para Sencillos y Respaldo `&range=` / HLS

Esta actualización **v0.2.5** acelera drásticamente las descargas offline (con indicador de velocidad y progreso en vivo), corrige el comportamiento de **Siguiente** al reproducir canciones individuales con radio automática, comparte la caché de `visitorData` entre módulos y añade respaldo automático **`&range=a-b`** y **HLS (`itag 234` AAC-LC)** inspirado en **Aeri** ante cortes `HTTP 403` en `1 MiB`.

---

## ✨ Novedades de la Versión 0.2.5

### ⚡ Descargas Rápidas y Velocidad en Vivo (`DownloadManager` + `MiniPlayer` + `TrackRow`)
- **Bloques acotados de `512 KiB` (`Range:`):** Restaura descargas en ráfaga con el mismo patrón que `YtAudioPlayer` (pasando de ~`51–55 KB/s` en `GET` sin acotar a **`292–791 KB/s`** medidos en Switch; p. ej. *Electro Disco Mashup* de `5.75 MB` en **`7.1 s`**).
- **Indicador de velocidad y porcentaje en vivo:**
  - En el **`MiniPlayer`** (`rightZone` ampliada a `365 px` para mantener `Play/Pausa` centrado): muestra `↓ XXX KB/s • XX%` (o `↓N XXX KB/s` con varias descargas activas) y se oculta al terminar.
  - En cada fila (**`TrackRow`**): muestra `XX% • XXX KB/s` mientras descarga y restaura la duración al finalizar.
- **Rotación de clientes y descarte de cuerpos de error:** `CurlHeaderDownload` descarta respuestas `HTTP >= 400` para no corromper el buffer y rota `VISIONOS` → `IOS` → `ANDROID_VR` ante `HTTP 403/404/410` (con `notifyObservers()` limitado a cada `350 ms`).

### 📻 Fix de *Siguiente* en Sencillos con Radio Automática (`YtEngine`)
- **Sin reiniciar la misma canción:** Cuando se pulsa **Siguiente** en una cola de 1 sola canción (`queue_.size() == 1`), Switube ahora queda en estado `Loading`, dispara o espera el sembrado de radio (`radioSeedInFlight_` / `pendingAdvanceAfterRadio_`) y salta directo a `queue_[1]` apenas cargan las pistas relacionadas (en lugar de reiniciar `queue_[0]`).

### 🛡️ Respaldo `&range=a-b` + Fallback HLS VOD (`itag 234` AAC-LC) Estilo Aeri
- **Caché global de `visitorData`:** `ensureVisitorData()` comparte `gSharedVisitorData` entre clientes con mutex para evitar peticiones redundantes.
- **Respaldo `&range=a-b` en `HTTP 403`:** Tanto `YtAudioPlayer` como `DownloadManager` cambian automáticamente al parámetro de consulta `&range=inicio-fin` si el header HTTP `Range:` recibe `HTTP 403`.
- **Fallback automático a HLS (`itag 234` / `233`):** `YtMusicClient::resolveHlsAudioSegments(...)` parsea el manifiesto VOD (`hlsManifestUrl`), limpia las cabeceras ID3v2 de cada segmento (`stripId3v2Header`) y entrega audio **ADTS AAC** puro tanto para streaming (`YtAudioPlayer` con cambio inmediato ante `403`) como para descargas offline (`.aac`, reconocido también por `findLocalAudioTrack` en la app y `phase2/sysmodule`).

---

# 🚀 Switube v0.2.4 — Rediseño Estilo Aeri / ytm-rs, Barra Inferior Unificada con Scrubber Táctil, Fondo Difuminado Real y Nuevo Sidebar

Esta actualización **v0.2.4** renueva por completo la experiencia visual y de navegación de **Switube**, adoptando un diseño limpio y minimalista inspirado en **Aeri / ytm-rs**: elimina controles duplicados unificando el reproductor en el `MiniPlayer`, añade **scrubber táctil** (toque y arrastre), **fondo ambiental difuminado real** en *En reproducción*, **tipografía `Inter`**, nuevo **sidebar con iconos vectoriales y logo `Switube`**, navegación fluida con **Joy-Con** y contraste pulido tanto en modo mando como táctil.

---

## ✨ Novedades de la Versión 0.2.4

### 🎨 Rediseño Estilo Aeri / ytm-rs (`Switube.nro`)
- **Tipografía `Inter` y tokens oscuros:** Incorporada `Inter-Regular/Medium/SemiBold.ttf` en `romfs:/fonts/` y paleta unificada (`#0C0A0E` pizarra profunda, carmesí `#FF3048` y pills blancos con texto oscuro).
- **Nuevo Sidebar con logo `Switube` e iconos vectoriales:** Logo circular rojo `#FF0033` estilo YouTube Music + iconos vectoriales para *Inicio*, *Buscar*, *Biblioteca*, *Descargas*, *En reproducción* y **⚙ Ajustes** fijado en la parte inferior con separador sutil y **sin scroll extra**.
- **Borde de foco refinado (`2px`):** Reducido `brls/highlight/stroke_width` de `5.0f` a `2.0f` con sombra suave en toda la aplicación.
- **Carátulas cuadradas limpias (`FILL`):** Eliminado el override de `ImageScalingType::FIT` en `loadRemoteImage()` para recortar portadas sin estiramiento vertical.

### 🎛️ Barra Inferior Unificada (`MiniPlayer`) + Scrubber Táctil
- **Un solo lugar para todos los controles (sin duplicación):**
  - **Izquierda:** Carátula `52×52`, título/artista, **♡ Me gusta** y **Descarga** en círculos translúcidos `36×36`.
  - **Centro:** `Aleatorio` (`22×22`), `Anterior`, botón circular blanco `Play/Pausa`, `Siguiente` y `Repetir` (`22×22`).
  - **Derecha:** Tiempo `pos / dur` en vivo y botón **Pantalla apagada / AOD** (ícono de luna).
- **Scrubber táctil en el borde superior:** Toque directo y arrastre horizontal (`PanGestureRecognizer`) en una zona táctil de `28px`, con barra ampliada en carmesí (`4.5px`), thumb circular blanco y vista previa en vivo del tiempo.
- **Hints dinámicos del botón `A`:** Muestra la acción exacta en el pie de Borealis (`Aleatorio`, `Anterior`, `Play` / `Pausa`, `Siguiente`, `Repetir: No/Todas/Una`, `Apagar pantalla`).

### 🌫️ Vista *En reproducción* Inmersiva y Fondo Difuminado Real
- **Diseño minimalista estilo Aeri:** Carátula grande (`330×330`) con título/artista multilínea contenidos (`setClipsToBounds` + `setWidth(330)`) a la izquierda y **letras sincronizadas flotantes** automáticamente a la derecha.
- **Blur ambiental real (`loadAmbientBlurTexture`):** Downsample de portada a `16×16` + 2 pasadas de blur gaussiano en CPU estirado por GPU con filtrado bilineal a 60 FPS (cero texto legible de la portada detrás de la letra).
- **Modo AOD mejorado:** Botones `|<`, `Pausa`, `>|` reemplazados por los mismos iconos vectoriales circulares del `MiniPlayer` en tono gris tenue seguro para OLED.

### 🎮 Navegación Joy-Con y Correcciones Visuales (Toque vs. Mando)
- **Foco directo en `MiniPlayer`:** Al entrar a *En reproducción* con `DRIGHT`, el foco cae directo en **Play/Pausa** del `MiniPlayer`; al navegar por las letras, pulsar **`B`** regresa directo a los controles.
- **Fix crítico en `FilterChip`, `makeActionButton` y `PlayPauseIcon`:** Comprobación de `brls::Application::getInputType() == brls::InputType::GAMEPAD` para evitar texto blanco sobre pill blanco en modo táctil y texto oscuro sobre highlight oscuro en modo mando.
- **BitChord v1.11.1:** Mejorado el logging de `playabilityStatus` (`reason` y `subreason` de `playerErrorMessageRenderer`) en `yt_music_client.cpp`.

---

# 🚀 Switube v0.2.3 — Modo AOD y Ahorro de Pantalla, Radio Automática en Sencillos, Auto-Resync de Letras y Estabilidad al Cambiar de Juego

Esta actualización **v0.2.3** incorpora un sistema completo de **Ahorro de Pantalla / Always-On Display (AOD)** con protección anti-quemado, reproducción continua estilo **Radio (`RDAMVM`)** al reproducir canciones individuales, **re-enganche automático de scroll en Letras** inspirado en BitChord, mejoras de resiliencia en streaming y una corrección crítica en el **Overlay + Sysmodule** al cambiar de juego en segundo plano.

---

## ✨ Novedades de la Versión 0.2.3

### 🌙 Pantalla y Batería: Modo AOD y Apagado de Retroiluminación (`Switube.nro`)
- **Nueva sección *Pantalla y Batería* en Ajustes + botón *Apagar pantalla* en *En reproducción*:**
  - **Apagado automático por inactividad:** Opciones `Manual`, `15 s`, `30 s`, `1 min` y `2 min` mientras suena música (ignora el drift estático de los Joy-Con, no se reinicia durante la carga entre pistas y se inhibe automáticamente mientras la vista de **Letras** está abierta).
  - **Dos modos de pantalla apagada:**
    - **Negra con info (AOD):** Fondo negro puro para paneles OLED (con brillo mínimo en Switch OLED y atenuación al `5%` en Switch Normal/Lite), reloj de pista, controles rápidos (`Anterior`, `Play/Pausa`, `Siguiente`, `Desbloquear`) y **Macro-Shift** automático entre 6 zonas sin solapamiento cada 40 s.
    - **Luz apagada del todo:** Apaga por completo la retroiluminación en modo portátil conservando controles físicos (`Y`, `L`/`R`, `ZL`/`ZR`) y despertar con `B`/`A`/`X` o **doble toque** en pantalla.
  - **Seguro anti-quemado configurable:** Apagado total automático tras `5 min`, `15 min` (por defecto) o `30 min` en AOD sin interacción (o `Desactivado`). Configuración persistente en `/config/Switube/screen_settings.json`.

### 📻 Radio Automática en Sencillos y Resiliencia de Streaming
- **Autoplay / Radio (`RDAMVM`) en pistas individuales:** Al reproducir una canción suelta o un *single* desde *Buscar*, *Inicio* o vista de sencillo, Switube genera automáticamente una cola de pistas relacionadas en YouTube Music para continuar reproduciendo música afín al terminar en vez de repetir la misma pista.
- **Streaming por bloques reforzado y auto-recuperación (`YtAudioPlayer` + `YtEngine`):**
  - Reutilización de conexión `CURL*` (HTTP Keep-Alive) entre fragmentos y descarte seguro de cuerpos HTTP de error (`403`/`429`/`5xx`) para evitar corrupción del buffer de audio, con reintentos y backoff exponencial.
  - Detección estricta de fin real de canción (`contentLength`, respaldo de duración y protección contra `PTS` negativo) y **re-resolución automática** de URL con reanudación en el segundo exacto ante cortes prematuros de red.

### 🎤 Letras Sincronizadas con Auto-Resync Inteligente (Estilo BitChord)
- **Seguimiento automático tras scroll manual:** Al desplazarte por la letra con pantalla táctil o mando, el auto-scroll se pausa temporalmente para dejarte leer y **vuelve a sincronizarse solo** sin necesidad de salir a *Controles*:
  - Re-enganche rápido en **`600 ms`** al pulsar/tocar un verso para saltar a ese tiempo o al detener el scroll táctil con la línea activa en pantalla (`2.5 s` con mando).
  - Re-enganche tras **`5 segundos`** de inactividad cuando estás leyendo lejos de la frase actual (mientras la canción está en reproducción; en pausa permanece fija).
  - Sincronización inmediata al adelantar/retroceder con **`ZL` / `ZR`** (`±10 s`) y entrada directa en la línea actual al pulsar *Abajo* desde **Controles**.

### 🛡️ Estabilidad del Overlay y Sysmodule al Cambiar de Juego (`Switube.ovl` `v0.2.3-lite1` + `exefs.nsp`)
- **Fix de pantalla negra al cambiar de juego con música en segundo plano:**
  - Eliminadas las **3 sesiones `bsd:u`** innecesarias del proceso `switube-background` (`0` sesiones de sockets ocupadas) y reducidas las sesiones `fsp-srv` a `2`, evitando bloquear el arranque de juegos que inicializan red en su pantalla inicial.
  - Desactivada la apertura de una **segunda sesión `audout:u`** en el overlay (`ult::Audio` deshabilitado manteniendo respuesta háptica) y añadida liberación automática de `audout` (`NXAudioSink::release()`) al pausar o detener el audio.
  - Eliminado el polling cada `200 ms` de `requestForeground` sobre `pm:dmnt` y `hid:sys`, ajustadas las prioridades cooperativas en el Core 3 (`52` / `53` / `50`) y suprimidas lecturas redundantes en la microSD.

---

# 🚀 Switube v0.2.2 — Letras Sincronizadas en Tiempo Real, Clientes InnerTube Actualizados y Pulido UI

Esta actualización **v0.2.2** integra letras sincronizadas en vivo dentro de *En reproducción*, actualiza los clientes InnerTube y el emparejamiento de cabeceras `googlevideo` tomando referencia de BitChord, refuerza la validación de descargas/actualizaciones y pule la interfaz de usuario.

---

## ✨ Novedades de la Versión 0.2.2

### 🎤 Letras Sincronizadas en *En Reproducción* (`Switube.nro`)
- **Vista integrada en el reproductor:** Al pulsar **Letras** en *En reproducción*, la columna izquierda conserva la **carátula, nombre de la canción y artista**, mientras la columna derecha oculta los controles para mostrar la letra (pulsa **Controles** o **`B`** para regresar).
- **Sincronización en tiempo real estilo karaoke:**
  - Obtiene letras sincronizadas de **YouTube Music** (`timedLyricsData` vía `ANDROID_MUSIC`) y utiliza **`LRCLIB`** (`/api/get` y `/api/search`) como respaldo automático para mostrar marcas `[mm:ss.xx]` en prácticamente cualquier pista, con texto plano como último recurso.
  - Resalta la línea activa en vivo, atenúa las líneas anteriores, realiza auto-scroll suave y permite pulsar **`A`** (o tocar) cualquier verso sincronizado para saltar directamente a ese segundo.

### 📡 Streaming InnerTube y Verificación de Descargas / Updates
- **Emparejamiento estricto de headers `googlevideo` (`c=`):** Tanto el reproductor (`YtAudioPlayer`) como el gestor de descargas (`DownloadManager`) envían el `User-Agent` (y `Origin`/`Referer` en clientes web) exacto del cliente que generó la URL (`IOS`, `ANDROID_VR`, `ANDROID_MUSIC`, `WEB_REMIX`, `TVHTML5`, `VISIONOS`), evitando errores `403` y throttling.
- **Clientes actualizados y fallback `IOS`:** Actualizados `WEB_REMIX` (`1.20260707.12.00`), `TVHTML5` (`7.20260707.07.00`), `ANDROID_VR` (`1.65.10`) y añadido fallback **`IOS` (`21.29.1`)** tras `VISIONOS`, seleccionando el formato de mayor bitrate (priorizando Opus sobre AAC).
- **Validación de integridad:** `DownloadManager` verifica que el total de bytes descargados coincida con `contentLength` antes de guardar la pista offline, y el auto-actualizador (`update.cpp`) comprueba que el tamaño descargado coincida con el asset publicado en GitHub Releases antes de extraerlo.

### 🎨 Pulido de Interfaz
- **Botones duales En orden / Aleatorio sincronizados:** En *Listas/Álbumes*, *Biblioteca (Favoritos)* y *Descargas*, el color destacado y el icono **`▶ `** cambian dinámicamente al botón activo (**Aleatorio** o **En orden**) según el estado de reproducción.
- **Ajustes (Cuenta de YouTube Music):** Corregida la superposición del subtítulo sobre el título de sección colocando la descripción debajo del encabezado, y eliminado el icono roto delante de *"Sincronizado con YouTube Music"*.

---

# 🚀 Switube v0.2.1 — Estabilidad en Segundo Plano y Reproducción Aleatoria / En Orden

Esta actualización **v0.2.1** corrige la interrupción del servicio de audio tras reproducir varias canciones seguidas mientras juegas y añade soporte completo para alternar entre reproducción **En orden** y **Aleatoria (Shuffle)** tanto en la aplicación principal como en el overlay.

---

## ✨ Novedades de la Versión 0.2.1

### 🛠️ Estabilidad del Motor en Segundo Plano (`exefs.nsp`)
- **Fix de corte tras 2–4 canciones en juego (ej. *Mario Kart*):** Reemplazada la creación de un `pthread` nuevo de 128 KiB en cada cambio de pista por un **hilo decodificador único y persistente** con pila estática BSS de 128 KiB en modo servicio (`threadCreate`). Esto elimina la fragmentación/agotamiento del heap estático de 1.5 MiB del sysmodule y evita deadlocks al encadenar pistas automáticamente.
- **Limpieza determinística entre pistas:** Reutilización de un único buffer PCM y cierre completo de contextos de FFmpeg y descriptores locales (`BufferReader`) antes de disparar `onComplete_()`.
- **Avance garantizado en descargas locales:** Corrección en el cálculo de fin de pista al recibir `AVERROR_EOF` sobre archivos descargados para encadenar sesiones largas sin detener la cola.

### 🔀 Dualidad Aleatorio / En Orden y Repetición
- **Aplicación Principal (`Switube.nro`):**
  - Botones duales **En orden** / **Aleatorio** en **Listas de reproducción y Álbumes** (`TrackListActivity`), **Favoritos** y **Descargas**.
  - Controles de **Aleatorio (Shuffle)** y **Repetir** (`Off` / `Una` / `Todas`) integrados en la barra de transporte de **En reproducción** (`NowPlayingTab`).
  - Al pulsar una canción dentro de una lista, favoritos, descargas o perfil de artista, se respeta si el modo aleatorio está activo o en orden secuencial.
- **Overlay (`Switube.ovl` `v0.2.1-lite1`) y Sysmodule (`0.2.1`):**
  - Acceso directo **`Reproducir aleatorio`** al inicio de la lista de *Canciones descargadas* dentro del overlay.
  - Sincronización IPC completa de los modos `Shuffle` y `Repeat` (`Off` / `One` / `All`) entre el overlay y el sysmodule (`Y` para Aleatorio y `X` para Repetir).

---

# 🚀 Switube v0.2.0 — Sincronización con Cuenta, Auto-Actualizador y Rediseño UI/UX

Esta actualización **v0.2.0** introduce vinculación oficial con tu cuenta de YouTube Music mediante código QR, sincronización completa de biblioteca, paginación infinita, auto-actualizador desde GitHub Releases, un rediseño visual completo en estilo obsidiana/carmesí y múltiples correcciones críticas de estabilidad.

---

## ✨ Novedades de la Versión 0.2.0

### 🔐 Cuenta de YouTube Music y Sincronización
- **Vinculación por Código QR (Google TV OAuth 2.0):** Escanea el código QR desde *Ajustes* (`google.com/device` / `youtube.com/activate`) para iniciar sesión sin contraseñas en la consola. La sesión se guarda en `/config/Switube/auth.json`.
- **Sincronización de Biblioteca:** Carga automática de tus canciones con **Me gusta** (`VLLM`), listas de reproducción y álbumes guardados en *Biblioteca*, además de recomendaciones personalizadas en *Inicio*.
- **Me gusta bidireccional:** Botón interactivo `♥` / `♡` en *En reproducción* (y atajo con **`Y`**) sincronizado en tiempo real con tu cuenta.

### 🎨 Rediseño UI/UX y Portadas HD
- **Tema Unificado Obsidiana & Carmesí:** Eliminadas las barras grises y el foco cian por defecto de Borealis; ahora la barra lateral es un card translúcido redondeado, el footer inferior es negro obsidiana (`#07070A`) y el foco usa tonos carmesí/coral.
- **MiniPlayer Flotante y Card *En Reproducción*:**
  - *MiniPlayer* rediseñado como cápsula flotante tipo cristal con sombra suave, borde de `1px` y barra de progreso en vivo en el borde inferior.
  - Vista *En Reproducción* convertida en un card flotante redondeado con carátula ambiental centrada y degradado interno sin cortes bruscos.
- **Portadas en Alta Resolución y Carga Rápida:** Escalado automático de miniaturas (`360px` en tarjetas, `240px` en filas/MiniPlayer, `544px` en *En reproducción* y `/hqdefault.jpg` para `i.ytimg.com`) con pool de 4 hilos y reutilización de conexiones `CURL*`.

### 🔄 Auto-Actualizador y Paginación Infinita
- **Actualizador Integrado (GitHub Releases):** Comprobación silenciosa al iniciar y manual desde *Ajustes* (con visor scrollable de *Changelog*), descarga automática de `Switube-Complete-SD.zip` (extrayendo `.nro`, `.ovl` y sysmodule con `minizip`) y aplicación segura al reiniciar.
- **Scroll Infinito:** Paginación automática al desplazarse o acercarse al final en *Inicio*, *Buscar*, *Biblioteca* (Favoritos y Playlists) y listas/álbumes.

### 🛠️ Correcciones de Estabilidad
- **Fix de crash Use-After-Free al navegar con joystick:** Corregidos los botones de transporte (`makePlayPauseButton`, `makePrevButton`, `makeNextButton`) y añadida limpieza segura de foco (`safeClearViews` / `safeRemoveView`) al actualizar listas dinámicas.
- **Fix de congelamiento al pausar tras avanzar pista:** Timeout acotado en `audoutWaitPlayFinish`, liberación de `sinkMutex_` en operaciones atómicas y transición segura en `playPause()`.
- **Fix de errores SSL en streaming e *Inicio*:** Limitado `CURLOPT_MAXCONNECTS = 1L` por hilo de imágenes para evitar el agotamiento de sockets BSD/TLS en Switch, además de límite de reintentos consecutivos en `YtEngine`.
- **Pulido general:** Eliminado el glifo roto `?` en botones de sincronización, corregido el subtítulo duplicado en *Inicio* y ocultadas las opciones de `Seek` del menú inferior en *En reproducción*.

### 📸 Galería de v0.2.0

| Inicio | Reproduciendo con MiniPlayer |
| :---: | :---: |
| ![Inicio](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/01-home.jpg) | ![Inicio reproduciendo](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/02-home-playing.jpg) |

| En Reproducción | Biblioteca Sincronizada |
| :---: | :---: |
| ![En reproducción](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/03-now-playing.jpg) | ![Biblioteca](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/05-library.jpg) |

| Descargas Offline | Ajustes (Cuenta, Idioma y Updates) |
| :---: | :---: |
| ![Descargas](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/04-downloads.jpg) | ![Ajustes](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/06-settings.jpg) |

| Menú Ultrahand | Overlay en Segundo Plano |
| :---: | :---: |
| ![Ultrahand](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/07-ultrahand.png) | ![Overlay](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/08-overlay.jpg) |

| Descargas en Juego (Overlay) | Reproduciendo en Juego (Overlay) |
| :---: | :---: |
| ![Overlay Descargas](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/09-overlay-downloads-ingame.jpg) | ![Overlay Reproduciendo](https://raw.githubusercontent.com/dl3g0/Switube/main/docs/screenshots/10-overlay-playing-ingame.jpg) |

---

# 🚀 Switube v0.1.0 — Lanzamiento Inicial

**Switube** es un cliente nativo de **YouTube Music** y motor de reproducción en segundo plano para **Nintendo Switch**, diseñado para funcionar sin necesidad de cuenta Premium ni emparejamiento con dispositivos externos.

Esta versión inicial **v0.1.0** incluye tanto la aplicación principal a pantalla completa (**`Switube.nro`**) como el paquete de reproducción en segundo plano para **Ultrahand / Tesla** (**`Switube.ovl` + `exefs.nsp`**).

---

## ✨ Novedades de la Versión 0.1.0

### 🖥️ Aplicación Principal (`Switube.nro`)
- **Interfaz Nativa en Borealis:** Navegación fluida con mando (D-Pad y Sticks) y soporte completo para pantalla táctil.
- **Inicio Dinámico Multi-Carrusel:** Carga automática de secciones personalizadas y globales de YouTube Music (*Selección rápida*, *Clásicos inolvidables*, *Esenciales de todos los tiempos*, *Nuevos lanzamientos*, *Canciones del momento para ti*, *Playlists de la comunidad*, *Álbumes y sencillos nuevos*, *Tendencias* y *Videos musicales nuevos*).
- **Búsqueda Avanzada con Filtros:** Búsqueda en tiempo real con chips de filtro por categoría (**Todos**, **Canciones**, **Videos**, **Álbumes**, **Artistas** y **Listas de reproducción**) y paginación continua (*Cargar más*).
- **Perfiles de Artista, Álbumes, Sencillos y Playlists:**
  - Vista de artista con foto de cabecera, suscriptores, canciones populares, discografía (álbumes/sencillos) y artistas relacionados.
  - Vista completa para álbumes, sencillos (*Singles / EPs*) y listas de reproducción con reproducción de cola completa.
- **Modo Offline y Gestor de Descargas (`.opus`):**
  - Descarga canciones y videos directamente desde cualquier lista (botón **`X`** al enfocar una pista), desde la barra lateral o desde la vista *En Reproducción*.
  - Almacenamiento local en `sdmc:/config/Switube/downloads/` con reproducción instantánea sin conexión a Internet.
- **Reproductor Completo y Mini-Player:**
  - Controles de transporte completos (*Play/Pausa*, *Anterior*, *Siguiente*, *Aleatorio / Shuffle*, *Repetir Todo / Una*), barra de progreso interactiva (±10 s) y control de volumen.
  - Audio nativo en alta calidad **Opus / AAC a 48 kHz** mediante `audout`.
- **Soporte Multilenguaje:** Detección automática del idioma de la consola (**Español** / **Inglés**) y cambio en caliente desde la pestaña *Ajustes*.

---

### 🎮 Overlay y Motor en Segundo Plano (`Switube.ovl` + `exefs.nsp`)
- **Música Mientras Juegas (Solo Descargas Offline):** Escucha **exclusivamente tus canciones descargadas** en segundo plano sin salir de tus juegos.
- **Sysmodule Ultraligero (`0x4200000000535755`):**
  - Huella de memoria reducida (~4 MB en RAM) con compilación minimalista de **FFmpeg** (demuxers `webm/matroska`, `mp4/mov`, `ogg` y decodificadores `opus` y `aac`) para total compatibilidad con los juegos de Nintendo Switch.
  - Adquisición diferida de `audout`: el servicio no reserva recursos de audio hasta que inicia la reproducción.
- **Overlay Interactivo para Ultrahand / Tesla:**
  - **Vista *En Reproducción*:** Navegación por zonas con D-Pad, Sticks o pantalla táctil sobre la barra de tiempo (±10 s), los 5 botones de transporte (*Repetir*, *Anterior*, *Play/Pausa*, *Siguiente*, *Aleatorio*) y la barra de volumen (pasos de 5%).
  - **Descargas Offline:** Reproduce al instante y filtra por nombre o artista cualquier canción descargada previamente desde la aplicación principal.

---

## 📦 Archivos de la Release e Instalación

Descarga **`Switube-Complete-SD.zip`** y extrae su contenido directamente en la **raíz de tu tarjeta microSD**:

| Ruta en la microSD | Descripción |
| :--- | :--- |
| `/switch/Switube/Switube.nro` | Aplicación principal a pantalla completa |
| `/switch/.overlays/Switube.ovl` | Overlay para Ultrahand / Tesla |
| `/atmosphere/contents/4200000000535755/exefs.nsp` | Sysmodule de audio en segundo plano |
| `/atmosphere/contents/4200000000535755/toolbox.json` | Configuración para Hekate Toolbox / Kosmos |

> **Recomendación:** Inicia la aplicación principal (`Switube.nro`) usando **Title Override** (manteniendo presionado **`R`** al abrir cualquier juego hasta entrar al *Homebrew Menu*) para disponer de toda la memoria RAM del sistema.

---

## 🙌 Créditos

- **[Switify](https://github.com/DomazinUS/Switify)** (*HiroshiYamauchi*) — Por el diseño de la interfaz de usuario e infraestructura visual en Borealis y el overlay.
- **BitChord** — Por la inspiración y referencia técnica en la integración con YouTube Music (InnerTube) en Nintendo Switch.
- **[Borealis](https://github.com/natinusala/borealis)** & **[libultrahand](https://github.com/ppkantorski/libultrahand) / libtesla** — Frameworks de interfaz gráfica y overlay para Nintendo Switch.
