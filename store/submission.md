# Microsoft Store submission

What to enter in Partner Center. The texts for each language are in `listing`; each file has the fields under
the names Partner Center uses. The fields take plain text: every product feature and every search term goes into
a field of its own, without the bullet. The logos and icons come from
`python tools\make_store_images.py`, the screenshots from `python tools\make_store_screenshots.py`.

| Partner Center | Where it is |
|---|---|
| Store listing: English (United States), German (Germany), Spanish (Spain), French (France), Portuguese (Brazil), Ukrainian (Ukraine) | `listing\en-us.md`, `de-de.md`, `es-es.md`, `fr-fr.md`, `pt-br.md`, `uk-ua.md` |
| Store logos: 1:1 App tile icon | `logos\app-tile-300x300.png` |
| Store logos: 1:1 box art, 2:3 poster art (meant for games, optional for apps) | `logos\box-art-2160x2160.png`, `logos\poster-1440x2160.png` |
| Screenshots: Desktop, in this order | `screenshots\<language>\1.png` to `4.png` (1920 x 1080) |
| Icons inside the MSIX package | `package\Assets` |

## The package

1. Reserve the name PDFjord in Partner Center as an MSIX app.
2. Copy the three values from **Product management → Product identity** into `package\identity.json`:

       { "Name": "Package/Identity/Name", "Publisher": "Package/Identity/Publisher", "PublisherName": "Package/Properties/PublisherDisplayName" }

3. Run `.\store\build_msix.ps1` and upload `dist-store\PDFjord_<version>_x64.msix`. The Store signs it.

For an update raise the version in `CMakeLists.txt` and `src\app.rc` first.

## The same in every language

- **Product name:** PDFjord
- **What's new in this version:** leave empty for the first release
- **Developed by:** Volodymyr Kuksynok
- **Copyright and trademark info:** © 2026 Volodymyr Kuksynok
- **Additional license terms:**

      PDFjord is free software under the GNU General Public License, version 3: https://www.gnu.org/licenses/gpl-3.0.html
      Source code: https://github.com/vkuksynok/PDFjord
      It uses Qt (GNU Lesser General Public License, version 3) and PDFium (BSD and Apache 2.0 licenses).

## Properties

- **Category:** Productivity
- **Personal information:** Yes. It opens the documents of the user and remembers their names, on the PC only.
- **Privacy policy URL:** https://github.com/vkuksynok/PDFjord/blob/main/PRIVACY.md
- **Website:** https://github.com/vkuksynok/PDFjord
- **Support contact info:** https://github.com/vkuksynok/PDFjord/issues
- **System requirements:** Windows 10 version 1809 or later, x64

## Age ratings

A productivity app. No violence, fear, sexual content, gambling, drugs or strong language. Users cannot talk to
each other or share content or their location. Nothing is sold. It has no web browser inside: links open in the
browser of the user.

## Notes for certification

    PDFjord is a desktop PDF reader. It needs no account and no internet connection.
    To test it, open any PDF: double-click it, drop it on the window, or choose File > Open.
    To test forms, open a PDF with form fields, click a highlighted field, type, and press Ctrl+S.
    Each document opens in its own window and its own process. This is intended.

## Restricted capability: runFullTrust

    PDFjord is a classic Win32 desktop program written in C++ with Qt and packaged as MSIX. It needs runFullTrust
    to run as a normal desktop process: to open the PDF files the user chooses in any folder, to save them in
    place, and to print through the Windows print dialog. It does not run with administrator rights, installs no
    services or drivers, and does not connect to the internet.
