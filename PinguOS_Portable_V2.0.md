# PinguOS Portable

#### Sistema Operativo escrito en C corriendo en kernel de Linux para sistema embebido



##### 🧠 Ideología

PinguOS Portable se enfoca en hacer el Sistema Operativo siempre usable, a toda costa, además tener animaciones fluidas tipo iOS, y personalización bien flexible como OneUI



##### 🖥️ Hardware

* Radxa ROCK 3C
* Pantalla Táctil DSI IPS 4.3" 800x400px
* Módulo de Red Móvil A7670SA
* Sensor de Temperatura Infrarroja MLX90614ESF
* Cámara sin filtro Infrarrojo OV5647
* 5 LEDs Infrarrojos 940mm 3W
* Placa de Carga de Batería de Litio TP4056
* Módulo de Detector de Carga en Batería MAX17043
* Micrófono INMP441
* Motor de Vibración
* Amplificador de Sonido MAX98357A I2S 3W
* Otros



##### 📟 PinguScript (Los comandos terminal propios)

🗒️ Nota: /\[\*]/ significa que la variable \* es opcional incluirla, \[\*] por el contrario es obligario incluir una variable

###### 🖥️ Sistema (todos los comandos empiezan por s)

* **s.info:** Muestra la información del sistema, CPU, RAM, Disco, y versión
* **s.ram /\[\*]/:** Mustra información de la ram: Tamaño, Uso, Libre, Velocidad y más
1. \* = *vivo /\[\*]/:* muestra en vivo toda la información actualizándose constantemente hasta que se presione una tecla
2. \* = *tam:* muestra solo el tamaño de la RAM
3. \* = *uso:* muestra solo el uso de la RAM
4. \* = *lib:* muestra solo el espacio libre de la RAM
5. \* = *vel*: muestra solo la velocidad de la RAM
* **s.alm /\[\*]/:** Muestra los datos de almacenamiento como el Nombre del disco, Uso, Libre, Tamaño total, particiones, velocidad y interfaz de conexión
1. \* = *vivo /\[\*]/:* Muestra la información actualizandose constantemente hasta que se presione una tecla
2. \* = *nom:* Muestra solo el nombre del disco
3. \* = *uso:* Muestra solo el uso del disco
4. \* = *lib:* Muestra solo el espacio libre del disco
5. \* = *tam:* Muestra solo el tamaño total del disco
6. \* = *part:* Muestra solo las particiones del disco
7. \* = *vel:* Muestra solo la velocidad de transferencia
8. \* = *int:* Muestra solo la interfaz de conexión
* **s.cpu /\[\*]/:** Muestra toda la información de la CPU, como la frecuencia, núcleos, hilos, uso, caché
1. \* = *vivo /\[\*]/:* Muestra la información actualizandose constantemente

##### 📱 Apps

El \* es que no estoy seguro si se puede o no

La mayoría de aplicaciones se van a replicar en C con LVGL para no tener virtualización pesada de Android corriendo sobre el Radxa

###### ⚙️ Sistema

* Archivos
* Teléfono
* Mensajes
* Cámara
* Galeria
* Reloj
* Contactos
* Ajustes
* Calendario
* Grabadora de Voz
* Calculadora
* Notas (Lee Markdown, PDF y TXT entre otros)
* Recordatorios
* Asistente
* PinguStore
* GamerHub
* Mapas
* Musica
* Navegador
* Terminal (aquí también está el SSH)
* Carpeta Asegurada

###### 📱 Otros

* YouTube
* Google
* Discord
* Pingus AI
* Drive
* Google Photos
* WhatsApp
* Sensores (Aquí también está WiFi)
* CapCortala
* OneDrive
* Correo
* Spectroid (FFT)
* Shazam \*
* NacoDroid (Tipo Modos y Rutinas)
* AutoClicker
* Casa
* Instagram \*
* SpeedTest
* Desmos
* TikTok \*
* PROTO
* Tailscale
* Generador de Frecuencia
* Robot36 (y las variantes)
* DevCheck
* Jellyfin
* WoL
* SnapSemilla
* X
* Threads
* Word
* PowerPoint
* Excel
* Telegram \*
* Audacity
* Pingus Display (Tipo Samsung Dex)
* PingTorrent
* PinguShare
* Visual Studio Lite
* RSS Radar
* Noticias
* Test de Reacción
* NFC Tools
* Radio

###### 🎮 Juegos (Tienda PinguStore)

* Roblox
* PingEmu (Emulación de juegos retro)
* Minecraft
* Piano
* 2 3 4 Players
* Akinator
* Caja : Arena
* Angry Birds 2
* Geometry Dash
* Pixel Art
* Progressbar 95
* Clash Royale
* Talking Tom 2
* Upload Labs
* Cat Simulator: Kitty Craft
* Buena Pizza Gran Pizza
* Goat Simulator
* City Smash
* Pou
* ACECRAFT
* Plantas Vs Combis
* Red Ball 4
* Solitario
* Candy Crush
* Bouncemasters
* 2048
* Tetris
* Doom
* Arkanoid

