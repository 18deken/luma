<p align="center">
  <img src="docs/header.png" width="560" alt="Luma">
</p>

<h1 align="center">Luma</h1>

<p align="center">Una app nativa para ver tus addons en Android TV y en el celular, escrita en C.</p>

Luma usa tu propia cuenta de Stremio y tus propios addons. La app viene vacía y solo reproduce los enlaces que tus addons devuelven.

## Funciones
- Inicio, Descubrir, Biblioteca y Búsqueda con los addons de tu cuenta
- Perfiles (hasta cinco por cuenta), Trakt, Continuar viendo sincronizado
- TV en vivo, el mejor stream con un clic y una bandeja de fuentes por addon
- Subtítulos con estilo, subtítulos forzados, subtítulos de imagen (PGS y otros)
- Dolby Vision, HDR10 y HLG donde el equipo los soporte; Dolby Digital, DTS y TrueHD
- Torrents (motor libtorrent), miniaturas al adelantar
- En el celular: tocar para abrir, deslizar para moverte y mantener presionado para el menú
- 28 idiomas

## Instalar
Descarga el APK desde [Releases](https://github.com/18deken/luma/releases), o el último que compiló GitHub en
[Actions](https://github.com/18deken/luma/actions) (Artifacts → luma-apk). Un solo APK sirve para equipos de 32 y 64 bits,
TV y celular. Android 5.0 o más nuevo.

## Compilar
GitHub compila el APK solo en cada cambio (`.github/workflows/android.yml`). Para publicar una versión: sube el número
en `pkg/appinfo.json` y crea la etiqueta `v<versión>`; la app avisa de la actualización a quien la tenga instalada.

## Créditos y licencia
Luma está basada en [Stremio Origin](https://github.com/stremio-origin/androidtv), un proyecto independiente con licencia
GPLv3, y se distribuye bajo la misma licencia (ver `LICENSE`). Las bibliotecas de terceros conservan sus propias licencias
(`third_party/`).

*Stremio™ es una marca de su dueño. Luma es independiente y no está afiliada, respaldada ni patrocinada por Stremio.*
