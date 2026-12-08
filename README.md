<p align="center">
  <img src="docs/header.png" width="560" alt="Luma">
</p>

<h1 align="center">Luma</h1>

<p align="center">Tus addons en Android TV, celular y tablet. Una app nativa, rápida y ligera, escrita en C.</p>

<p align="center">
  <a href="https://github.com/18deken/luma/releases/latest"><b>Descargar la última versión</b></a> ·
  <a href="docs/install.md">Cómo instalar</a>
</p>

Luma usa tu propia cuenta de Stremio y tus propios addons. La app viene vacía y solo reproduce los enlaces que tus addons devuelven.

## Dos apps, una sola Luma

| | Luma TV | Luma Móvil |
|---|---|---|
| Para | Android TV, Google TV, Fire TV | Celulares y tablets Android |
| Se maneja con | El control remoto | El dedo: vertical u horizontal |
| Archivo | `luma-tv-<versión>.apk` | `luma-movil-<versión>-arm64-v8a.apk` |

Las dos son la misma app (`app.lumatv.mx`), firmadas con la misma llave: cada versión nueva se instala encima de la anterior sin perder tu sesión ni tus ajustes, y la app te avisa cuando hay una.

## Funciones
- Inicio, Descubrir, Biblioteca y Búsqueda con los addons de tu cuenta
- Perfiles (hasta cinco por cuenta), Trakt, Continuar viendo sincronizado
- TV en vivo, el mejor stream con un toque y una bandeja de fuentes por addon
- Subtítulos con estilo, subtítulos forzados y de imagen (PGS, VobSub), sincronía y tamaño
- Dolby Vision, HDR10 y HLG donde el equipo los soporte; Dolby Digital, DTS y TrueHD
- Torrents con motor propio y miniaturas al adelantar
- **En el celular:** barra de pestañas, gestos, *picture-in-picture*, descargas para ver sin internet, mandar a la TV con el celular como control remoto y diseño más ancho en tablets
- 28 idiomas

## Instalar
Descarga el APK de [Releases](https://github.com/18deken/luma/releases/latest) y ábrelo. En una TV, la forma más fácil es la app *Downloader* con el código:

```
4371976
```

(lleva siempre a la versión más nueva: `https://github.com/18deken/luma/releases/latest/download/luma-tv.apk`)

Más detalles en [docs/install.md](docs/install.md).

## Para desarrollar
- GitHub compila las dos apps en cada cambio (`.github/workflows/luma.yml`); los APK de prueba quedan en *Actions → Artifacts*.
- **Publicar una versión:** *Actions → Luma APKs → Run workflow → Publicar*. El número sube solo y se crea el release.
- Código: `src/core`, `src/ui`, `src/screens` (compartido), `src/phone` (pantallas del celular), `src/platform/androidtv`, `androidtv/` y `android-phone/` (las apps de Android).
- Registros que comparten los usuarios: se abren con [docs/logs-reader.html](docs/logs-reader.html) y la llave privada del proyecto.

## Créditos y licencia
Luma está basada en [Stremio Origin](https://github.com/stremio-origin), un proyecto independiente con licencia GPLv3, y se distribuye bajo la misma licencia (ver `LICENSE`). Las bibliotecas de terceros conservan sus propias licencias (`third_party/licenses`).

*Stremio™ es una marca de su dueño. Luma es independiente y no está afiliada, respaldada ni patrocinada por Stremio.*
