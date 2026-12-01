# Magic Sand como caja negra TCP

Magic Sand expone a un cliente externo el relieve de la arena y recibe la imagen que debe proyectar. Esta interfaz, llamada **MSND v1**, deja en el motor la adquisición de profundidad, el filtrado, el plano de referencia, la calibración Kinect–proyector y la presentación de la imagen. El cliente puede ser SandBox Games u otro programa que implemente el mismo contrato. El cliente decide cómo interpretar el relieve y cómo generar el cuadro completo, incluidas las reglas y la interfaz del juego.

```mermaid
flowchart LR
    K["Kinect v1<br/>profundidad"] --> M["Magic Sand<br/>adquisición, calibración y proyección"]
    M -->|"0x01 · cuadrícula de elevación por TCP"| J["Cliente externo<br/>lógica del juego y generación de imagen"]
    J -->|"0x10 · cuadro RGB o RGBA por TCP"| M
    M --> P["Proyector<br/>imagen sobre la arena"]
```

Ambas direcciones usan una sola conexión TCP. El cliente puede enviar video aunque todavía no haya consumido un mapa. Cada lado trabaja a su propio ritmo. El puente mantiene una ranura para el mapa por enviar y otra para el video por presentar. Un cuadro nuevo puede sustituir al pendiente en cada ranura. TCP entrega en orden los bytes enviados por cada lado. MSND carece de una confirmación de proyección y de un campo que vincule un cuadro de video a un mapa concreto.

## Conexión

El motor escucha en `0.0.0.0:7000` por defecto. Abre el puente desde el panel **External Engine (TCP HAL)**, con la tecla `B` o con `MAGIC_SAND_AUTO_TCP=1` al arrancar. Puedes cambiar el puerto en el panel o con `MAGIC_SAND_TCP_PORT` entre `1024` y `65535`. En el mismo equipo, el cliente se conecta por defecto a `127.0.0.1:7000`. El socket acepta un cliente activo. Una conexión nueva sustituye a la anterior. Usa el puente en una red de confianza, porque carece de autenticación y cifrado.

El intercambio puede empezar después de abrir el socket. El cliente puede enviar `0x11` para solicitar otra cuadrícula antes de consumir mapas, y debe usar las dimensiones del encabezado de cada mapa recibido.

## Cabecera común de MSND v1

Cada mensaje consta de 16 bytes de cabecera seguidos por la carga útil. El receptor lee exactamente esos tamaños. Una lectura de TCP puede contener parte de un mensaje o bytes de varios mensajes. Los números de varios bytes están en orden **little-endian**. Los campos `float32` usan IEEE 754 de precisión simple.

| Desplazamiento | Tipo | Campo | Valor |
| ---: | --- | --- | --- |
| 0 | 4 bytes | Firma | ASCII `MSND`, bytes `4d 53 4e 44` |
| 4 | `uint8` | Versión | `1` |
| 5 | `uint8` | Tipo de mensaje | `0x01` elevación, `0x10` video, `0x11` configuración, `0x12` limpiar, `0x7f` ping y `0x80` pong |
| 6 | `uint16` | Flags | `0x0001` indica zlib en los píxeles de un cuadro de video. En elevación, el motor escribe `0`. |
| 8 | `uint32` | Longitud | Bytes de la carga útil, incluidos los subencabezados. Excluye los 16 bytes de cabecera común. El servidor admite hasta 8 MiB por mensaje entrante. |
| 12 | `uint32` | Secuencia | Contador del emisor. Puede haber saltos entre mapas recibidos. El motor ignora la secuencia de los mensajes del cliente. |

## Salida del motor · mapas de elevación `0x01`

### Del Kinect a la cuadrícula

1. `KinectGrabber` adquiere profundidad y la filtra. `KinectProjector` conserva el cuadro filtrado en `FilteredDepthImage`. En cada actualización, `ofApp` actualiza el Kinect y la región de arena (ROI) antes de actualizar el puente.
2. Con un cliente conectado, el puente intenta muestrear a la frecuencia objetivo. La configuración inicial es **160 columnas × 120 filas a 30 Hz**. La cadencia efectiva depende del bucle principal y de la conexión. Un mismo cuadro del Kinect puede alimentar varios mapas. Para usar datos reales, el motor exige una profundidad recibida hace menos de un segundo y una ROI de más de 8 píxeles en cada eje.
3. El puente distribuye las celdas sobre la ROI en coordenadas normalizadas. Para la celda `(fila, columna)`, su centro es `u = (columna + 0.5) / columnas` y `v = (fila + 0.5) / filas`. El origen de la ROI en píxeles se aplica dentro del motor. En cada eje, la posición de muestreo es el origen de la ROI más la coordenada normalizada multiplicada por su tamaño. Cuando corresponde girar la vista, el motor usa `(1 − u, 1 − v)`. En datos reales, el giro combina con XOR la orientación de la calibración y **Inverted**. El mapa sintético usa solo **Inverted**.
4. Si cada celda abarca al menos 6 píxeles del Kinect en ambos ejes, el puente mide cuatro puntos en los centros de los cuadrantes de la celda y promedia los válidos. Para estos puntos limita cada coordenada normalizada al intervalo `[0.001, 0.999]`. Para celdas más pequeñas usa el centro. El motor toma la profundidad filtrada del píxel correspondiente, la convierte a coordenadas del mundo y evalúa `−(aX + bY + cZ + d)` con el plano base activo. La elevación se expresa en milímetros. El valor cero es el plano de referencia. Las alturas por encima del plano son positivas y las excavaciones son negativas.
5. El puente acepta muestras finitas estrictamente entre `−300` y `+300` mm. Con **Hand Filter** activo, valor predeterminado, también descarta las muestras superiores a `110` mm. Una celda sin muestras aceptadas durante el muestreo de una ROI válida conserva su último valor aceptado, inicialmente cero. Si falta profundidad reciente o una ROI válida, el motor envía una cuadrícula de ceros. El bit `0x10` indica que al menos una celda contiene una medición aceptada en este muestreo, o que el mapa es sintético. MSND v1 carece de una máscara de validez por celda.

**Advanced → Set sea level from sand** toma la mediana de las muestras válidas de una cuadrícula de 15 × 15 en la zona central de la ROI y desplaza el plano base para situarlas alrededor de 0 mm. **Vertical offset** ajusta esa referencia y **Reset sea level** recupera el plano de calibración. El puente usa el plano activo y reinicia los valores conservados al cambiar el plano, la ROI o la resolución de la cuadrícula.

### Carga útil de elevación

Los desplazamientos se cuentan desde el inicio de la carga útil, inmediatamente después de la cabecera común.

| Desplazamiento | Tipo | Campo |
| ---: | --- | --- |
| 0 | `uint16` | Columnas de la matriz |
| 2 | `uint16` | Filas de la matriz |
| 4 | `float32` | Ancho de la ROI en píxeles del Kinect |
| 8 | `float32` | Alto de la ROI en píxeles del Kinect |
| 12 | `uint8` | Bits de estado |
| 13–15 | 3 bytes | Reservados, emitidos con valor cero |
| 16 en adelante | `int16[filas × columnas]` | Elevación en décimas de milímetro, por filas y sin relleno |

La muestra `(fila, columna)` se encuentra en el índice `fila × columnas + columna`, a partir de cero. El motor codifica `floor(elevación_mm × 10 + 0.5)` y limita el entero a `[−32000, 32000]`. El cliente debe leer un entero **con signo** y dividirlo por diez. Por ejemplo, los bytes `83 ff` codifican `−125`, es decir, `−12.5 mm`. Un mapa de 160 × 120 tiene **38.416 bytes de carga útil** y **38.432 bytes de mensaje completo**. El mapa sale sin compresión.

| Bit | Significado |
| --- | --- |
| `0x01` | Calibración Kinect–proyector disponible |
| `0x02` | Opción **Inverted** activa. La orientación ya está aplicada en la cuadrícula. |
| `0x04` | Mapa sintético del motor |
| `0x08` | Filtro de oclusión activado |
| `0x10` | Al menos una celda medida en este muestreo o mapa sintético |

El cliente trabaja con la posición de fila y columna y su equivalente normalizado. La carga útil lleva las dimensiones de la ROI en píxeles. Su origen, las matrices de calibración, la profundidad cruda, la imagen RGB del Kinect y las coordenadas absolutas o 3D por celda permanecen dentro del motor.

## Entrada del motor · cuadros de proyección `0x10`

El cliente manda un cuadro completo, en la misma orientación lógica que la cuadrícula. Cada posición normalizada de la imagen corresponde a la misma posición normalizada del mapa. El motor ajusta la imagen a la ROI y a la calibración del proyector.

| Desplazamiento | Tipo | Campo |
| ---: | --- | --- |
| 0 | `uint16` | Ancho del cuadro, de 16 a 2560 píxeles |
| 2 | `uint16` | Alto del cuadro, de 16 a 1600 píxeles |
| 4 | `uint8` | Canales por píxel, 3 para RGB o 4 para RGBA |
| 5 | `uint8` | Modo de presentación |
| 6–7 | 2 bytes | Reservados. El cliente debe escribir cero. |
| 8 en adelante | bytes | Píxeles intercalados en orden RGB o RGBA, fila a fila desde la esquina superior izquierda, sin relleno |

Si el flag `0x0001` de la cabecera común está activo, solo los bytes de píxeles se comprimen con **zlib**. Los ocho bytes del subencabezado de video siempre se envían sin compresión. La secuencia de píxeles tras la descompresión debe medir exactamente `ancho × alto × canales` bytes. En un cuadro sin compresión, la longitud en cabecera es `8 + ancho × alto × canales`. En uno comprimido, es `8 + longitud_del_bloque_zlib`. El límite de 8 MiB se aplica a la carga útil transmitida en ambos casos.

| Modo | Efecto cuando el motor está en ejecución |
| --- | --- |
| `0` | Usa la opción **Blend Over Topography** del operador. También es el comportamiento de los valores sin asignar. |
| `1` | Dibuja la topografía local debajo de la imagen externa. Los canales alfa de RGBA permiten verla. |
| `2` | Sustituye la topografía por la imagen externa. Con calibración, el motor pinta de negro fuera de la malla. |

### Del socket al proyector

1. En Linux, el hilo de red reconstruye la cabecera y la carga útil. Cierra la conexión si la firma o la versión son incorrectas, si la longitud excede el límite o si vence la espera para completar un mensaje. También la cierra si el video tiene dimensiones o canales inválidos, o si el tamaño de un cuadro sin comprimir es incorrecto. Un error de zlib o una longitud descomprimida incorrecta descartan ese cuadro y mantienen la conexión.
2. El hilo de red coloca el cuadro decodificado en la ranura de entrada. En la siguiente actualización disponible, el hilo principal copia sus píxeles a una textura OpenGL y conserva esa textura hasta recibir otra imagen o procesar una limpieza. Si el cliente se desconecta, el puente sigue escuchando y puede seguir mostrando el último cuadro. El operador puede limpiar la imagen en el panel.
3. En la ventana del proyector, el motor dibuja la textura sobre una malla de **16 × 12 subdivisiones**. Convierte los vértices de la ROI a coordenadas del proyector mediante la calibración y la profundidad de referencia del plano base. Si falta calibración o algún eje de la ROI mide 10 píxeles o menos, la textura ocupa el rectángulo de la ventana del proyector. En **Setup** también se puede mostrar el video recibido. Durante la calibración, la ventana queda bajo el control del calibrador.

## Mensajes de control

| Tipo y dirección | Carga útil y efecto |
| --- | --- |
| `0x11` Cliente → motor | Tres `uint16` little-endian en este orden, columnas `16–640`, filas `12–480` y frecuencia objetivo `1–60 Hz`. Un valor fuera del rango conserva el ajuste anterior de ese campo. Se requieren al menos 6 bytes. El motor ignora los adicionales, incluido el `uint16` reservado que envía SandBox Games. |
| `0x12` Cliente → motor | Carga vacía. Marca la textura actual para ocultarla en el siguiente ciclo del motor. Un cuadro pendiente en la ranura de entrada puede presentarse en ese mismo ciclo. |
| `0x7f` Cliente → motor | Ping con carga opcional. |
| `0x80` Motor → cliente | Pong con los primeros cuatro bytes del ping, o todos si contenía menos de cuatro. Sirve para comprobar la conexión. |

## Verificación sin Kinect

Compila el [AppImage de Linux](build-linux.md) y abre el puente con una cuadrícula que contiene un montículo y una excavación en movimiento.

```bash
MAGIC_SAND_AUTO_TCP=1 MAGIC_SAND_SYNTHETIC_MAP=1 ../executables/Magic-Sand-x86_64.AppImage --no-kinect-setup
```

Conecta el cliente, verifica que los mensajes `0x01` traigan los bits `0x04` y `0x10`, y envía un cuadro `0x10` de un color conocido. Comprueba ese color en la ventana del proyector. Esta prueba cubre el intercambio y el dibujo de la imagen. Comprueba la captura física y la alineación con el Kinect y el proyector instalados.

Implementación de referencia en [SandboxTcpBridge.cpp](../src/Bridge/SandboxTcpBridge.cpp), [KinectProjector.cpp](../src/KinectProjector/KinectProjector.cpp) y [ofApp.cpp](../src/ofApp.cpp).
