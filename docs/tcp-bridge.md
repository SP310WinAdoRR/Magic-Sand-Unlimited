# Puente TCP de Magic Sand

Magic Sand usa el Kinect para calcular la elevación de la arena y presenta imágenes en el proyector. El cliente externo recibe el relieve y devuelve cuadros de video. El motor conserva el control de la calibración y la proyección. Las reglas del juego corresponden al cliente.

## Conexión local

Abre el puente desde el panel del motor o con `B`. El cliente se conecta al puerto TCP `7000` salvo que el operador elija otro. El servidor escucha en todas las interfaces IPv4 y acepta una conexión activa. Usa una red de confianza, porque el protocolo carece de autenticación y cifrado.

Para verificar el intercambio en escritorio, compila el [AppImage de Linux](build-linux.md) y ejecútalo con:

```bash
MAGIC_SAND_AUTO_TCP=1 MAGIC_SAND_SYNTHETIC_MAP=1 ../executables/Magic-Sand-x86_64.AppImage
```

El mapa sintético comprueba transporte y proyección. La calibración, el controlador del Kinect y el filtro de profundidad se comprueban con la instalación física o con cuadros de profundidad reproducidos antes del filtrado.

## Formato MSND v1

Los campos numéricos se codifican en little-endian. La cabecera de 16 bytes contiene la firma ASCII `MSND`, versión `uint8`, tipo `uint8`, flags `uint16`, longitud de la carga `uint32` y secuencia `uint32`. El servidor acepta cargas de hasta 8 MiB.

| Tipo | Dirección | Carga útil |
| --- | --- | --- |
| `0x01` Elevación | Motor → cliente | Columnas y filas `uint16`, ancho y alto de la región `float32` en píxeles del Kinect, un byte de estado, tres bytes reservados y muestras `int16` por filas en décimas de milímetro. La configuración inicial es 160 × 120 a 30 Hz. |
| `0x10` Video | Cliente → motor | Ancho y alto `uint16`, canales `uint8`, modo de renderizado `uint8`, dos bytes reservados y píxeles RGB o RGBA. El flag `0x0001` indica compresión zlib. |
| `0x11` Configuración | Cliente → motor | Columnas, filas y frecuencia deseada, cada una `uint16`. El cliente Python agrega un `uint16` reservado. |
| `0x12` Limpiar proyección | Cliente → motor | Carga vacía. |
| `0x7F` Ping / `0x80` Pong | Cliente → motor / motor → cliente | El motor devuelve hasta los primeros cuatro bytes del ping. |

En elevación, el byte de estado indica calibración (`0x01`), montaje invertido (`0x02`), mapa sintético (`0x04`), filtro de oclusión activo (`0x08`) y cuadro apto para ajustar el cero (`0x10`).

El hilo de red decodifica el video y publica el último cuadro disponible. El hilo de OpenGL sube la textura y dibuja la malla calibrada. En escritorio sin calibración, el motor usa la ventana del proyector completa. La elevación se muestrea en el hilo principal para acceder a los datos del Kinect.

## Orientación y altura cero

**Inverted** gira la cuadrícula 180° en C++ y usa la misma orientación para colocar el cuadro recibido en el proyector. El cliente TCP recibe las celdas ya orientadas. El bit de inversión es informativo.

En **Advanced → Set sea level from sand**, C++ toma la mediana de muestras de profundidad válidas de la zona de arena y sitúa ese plano a 0 mm. **Vertical offset** permite ajustar la referencia manualmente y **Reset sea level** recupera la referencia de la calibración física. El ajuste se guarda en la configuración del Kinect.
