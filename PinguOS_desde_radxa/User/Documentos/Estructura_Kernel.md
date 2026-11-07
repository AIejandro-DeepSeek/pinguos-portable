# 🔧Estructura Kernel

#### Mini PinguOS



##### ⚙️Características:

* Priorizar **siempre** que el sistema funcione a toda costa (implementando funciones que eviten dejar el sistema inutilizable)
* Manejo de memoria RAM inteligente (que el sistema evite la fuga de RAM y sobreconsumo de esta, eliminando procesos innecesarios o si es una APP la que causa el problema advertir al usuario que se cerrará la APP y el motivo)
* Trata de hacerlo lo más robusto posible, que tenga una solución a cualquier error posible
* Si algo falla, ej: una sincronización con un sensor, 1. el sistema trata de sincronizarse nuevamente 2. Si no se puede sincronizar, Envía una notificación al usuario del fallo (si hay alguna app usando el sensor, dejar la app con lecturas de - para evitar lecturas erróneas)
* Ser lo más modular, estructurado y ordenado posible para evitar enredos y ser fácil de leer el código
* Manejo de CPU inteligente (evitar estar estresar la CPU durante mucho tiempo, controlar la temperatura y ajustar la velocidad respecto a la temperatura, si no se puede hacer nada con la temperatura (ni bajando la velocidad sirve) emitir alerta al usuario y apagarse por seguridad)
* Ser modular con sensores igualmente, (ojalá tener un script por separado llamado "drivers") para que cuando se conecte un sensor nuevo pueda hasta vincularse y funcionar sobre la marcha dando notificaciones al usuario del dispositivo conectado o desconectado por igual
* WatchDog de FreeRTOS a 3-5 segundos por si alguna app se congela o falla
* Si sufre de un error mayor al grado I registra el código de error (4 bytes) en el NVS
* El Kernel se posiciona en Prioridad Alta y el kernel deja la UI y las Apps en Prioridad Media/Baja



##### 📃 Instrucciones \& Info:

El dispositivo donde se instalará el OS es un ESP32 normal de 4MB ROM y 512KB RAM, así que si el sistema no detecta una SD conectada con la UI de LVGL, se inicia en modo terminal hasta que se detecte la SD



Hardware y Sensores (Orden del más importante al menos importante):

1. 🖥️ Pantalla: TFT ILI9341 2,8" 240x320px Táctil
2. 💳 Tarjeta SD: UI del Sistema, Apps, Fotos, Videos (MJPEG) y Documentos
3. 📡 Sensor IR (para detectar el mando (por si el táctil falla))
4. 📺 Pantalla LCD 16x2 (por si la pantalla principal falla)
5. 🔦 LED (para indicar el estado del sistema)



##### 📉Degradación:

1. Sistema Normal UI y LVGL
2. Alertas sobre UI
3. Restricción de APPs conflictivas |Error Grado I
4. Modo Terminal: (con LVGL sin UI, escribir comandos con teclado en pantalla (comandos fáciles de usar), uso de terminal generalmente si ocurre falla con el SD o con la UI
5. Modo Terminal II: Sin LVGL usando la librería base TFT\_eSPI y búfer estático (por si hay errores de memoria RAM) (escribir comandos con teclado en pantalla), uso generalmente si ocurren fallas con LVGL | Error Grado II
6. BSOD: Muestra la razón del error y lo que causó el error
7. Modo Terminal III: Usando el LCD para mostrar el BSOD y luego dejar mostrar botones interactivos con el mando IR | Error Grado III
8. Códigos LED: Códigos de Parpadeo para indicar el estado (o el error) | Error Grado IV



##### ⌨️Comandos Terminal (PinguScript):

1. ###### Sistema
* **info**: Muestra la versión del OS y Kernel, tiempo de encendido y el modo de degradación
* **ram**: muestra la RAM consumida / libre, fragmentación y bloque de memoria más grande

  1. *vivo*: muestra los datos en tiempo real hasta que se presione un botón
  2. *<1-4>*: Muestra un único estado (1 = RAM Consumida, 2 = RAM Libre, 3 = Fragmentación, 4 = Bloque de memoria más grande)
* **cpu**: Estado de carga de los 2 núcleos, junto con su frecuencia y temperatura

  1. *vivo*: Muestra el estado en tiempo real hasta que se presione un botón
  2. *<1-4>*: Muestra un único estado: 1 = Núcleo 0, 2 = Núcleo 1, 3 = Frecuencia, 4 = Temperatura
* **temp**: Muestra la temperatura registrada de todos los sensores disponibles

  1. *vivo*: Muestra la temperatura actualizandose constantemente hasta apretar algún botón
  2. *<id>*: Muestra la temperatura solo de un único sensor *(id)*
* **rst**: Reinicia el sistema en 10 segundos

  1. *<tmp>*: Reinicia el sistema en *<tmp>* segundos
* **lpn**: Limpia la consola
* **mem**: Muestra la memoria del sistema libre y consumida
* **ayd**: muestra los comandos del sistema

  1. *<comando>*: muestra ayuda específica a un comando
* **log**: muestra los últimos 5 errores guardados

  1. *exp <ruta>*: exporta los errores a *<ruta>*
  2. *<nbr>*: muestra los últimos *<nbr>* errores
  3. *el*: elimina los registros
  4. *alt*: alterna entre activar / desactivar los logs
* **mod <1-8>**: fuerza un grado de degradación
* **sdw**: apaga el sistema en 10 segundos

  1. *<tmp>*: apaga el sistema en *<tmp>* segundos
* **eco** **<txt>**: repite texto
* **cbp**: calibra la pantalla

###### 2\. Archivos

* **m.lst** **<ruta>**: muestra una lista de archivos y carpetas dentro de un directorio (el quievalente a dir en windows)
* **m.crt <nombre\_del\_archivo.extensión>**: crea un archivo en blanco
* **m.ela <nombre\_del\_archivo.extensión>**: elimina un archivo
* **m.elc <nombre\_de\_carpeta>**: elimina una carpeta
* **m.opn** **<nombre\_del\_archivo.extensión>**: intenta abrir un archivo (solo si es compatible)
* **m.ubi <ruta>**: se ubica en la ruta especificada
* **m.arb**: muestra el árbol completo desde la ruta de la consola (máximo 3 niveles)

  1. *<ruta>*: muestra el árbol completo desde la ruta especificada
  2. *ign <extensión>*: muestra el árbol ocultando archivos con la extensión
* **m.bsc** **<nombre\_del\_archivo (.extensión (opcional))>**: busca un archivo desde la ruta de la consola

  1. *<ruta>*: busca el archivo desde la ruta especificada
* **m.spc <nombre\_de\_archivo.extensión>**: da las especificaciones de un archivos y los metadatos

###### 3\. Sensores

* **s.lst**: lista todos los sensores detectados
* **s.scn**: fuerza el escaneo de sensores
* **s.dsc <id (ids ,)>**: desactiva un o unos sensor/es
* **s.act <id (ids ,)>**: activa un o unos sensor/es
* **s.ver <id (ids ,)>**: lee un o unos sensor/es

  1. *vivo*: lee los/el sensor/es hasta apretar un sensor

