# PDFjord

A PDF viewer for Windows that opens fast and fills in PDF forms. C++20, Qt 6 and
[PDFium](https://pdfium.googlesource.com/pdfium/), the PDF engine used by Chrome.

Run `dist\PDFjord.exe`, drop a PDF on the window, or pass file names on the command line.
To open PDFs with a double click, right-click one, choose **Open with → Choose another app**, and pick
`PDFjord.exe` there with "Always use this app".

- Every document is its own window and its own process. Nothing from the last session is reopened.
- Opening a file that is already open brings its window forward.
- Fillable fields are tinted teal. Click or press Tab, type, then Ctrl+S.
- The file is not locked while it is open.
- The look is that of MarkPad++ in teal: Midnight (dark), Daylight (light), or the same as Windows
  (**View → Theme**, or the bottom right corner).
- English, German, Spanish, French, Portuguese (Brazil) and Ukrainian. The language is that of Windows, or the one
  chosen in **View → Language**, which applies at once.

| Keys | |
|---|---|
| Ctrl+O, Ctrl+S, Ctrl+Shift+S, Ctrl+P, Ctrl+W | open, save, save as, print, close |
| Tab, Shift+Tab, Enter, Esc | next field, previous field, next field, leave the field |
| Ctrl+F, F3, Shift+F3 | find, next, previous |
| Ctrl+wheel, Ctrl +/-, Ctrl+0, Ctrl+1, Ctrl+2 | zoom, 100 %, fit width, fit page |
| Ctrl+G, F4, Alt+Left | go to page, bookmarks, back after a link |
| Ctrl+R, F11 (or Esc) | rotate, full screen (and back) |

## Limits

- Only real form fields can be filled in. A box that is merely drawn on the page is not a field.
- Scripts inside PDFs do not run, so totals that a form calculates by itself stay empty.
- Forms in Adobe's dynamic XFA format can only be filled in with Acrobat; PDFjord says so when it meets one.
- Forms that carry a second, XFA copy of their data lose that copy when saved, because Acrobat would show it
  instead of what was typed. If such a form is signed it is left alone, and Acrobat may show the old values.

## Building

    .\build.ps1            # needs Visual Studio with C++, and Qt 6 (path: -Qt)
    .\build.ps1 -Tests     # also builds the test programs
    python tests\run_all.py

`run_all.py` needs `pip install pypdf pillow`. It opens some windows for a few seconds.
What needs its window in front, or the clipboard, runs on a hidden desktop (`tests\own_desktop.py`).
`tests\stress.py 60 some.pdf other.pdf` uses everything on randomly damaged copies of the given files.
`tests\startup_bench.ps1 -Pdf file.pdf [-Cold]` measures the time from starting the program
to the first page on screen.

To run on a PC without Visual Studio, copy the whole `dist` folder and install the
Microsoft Visual C++ Redistributable (x64).

For the Microsoft Store `.\store\build_msix.ps1` makes an MSIX package; see `store\submission.md`.

## Translations

The texts are in `i18n\pdfjord_*.ts` and end up inside the program. After changing a text in the sources:

    cmake --build build\release --target update_translations    # adds it to the .ts files
    python tests\check_translations.py                          # finds what is missing

For another language add its `.ts` file in `CMakeLists.txt` and its name in `src\Language.cpp`;
`tests\window_test.cpp` (`languages`) wants a few of its words.
The dialogs of Windows itself (open, save, print) are in the language of Windows.

## How it works

- `PdfEngine` owns PDFium on one thread. It starts before Qt does, so the first page is drawn
  while the window is still being created. Callers queue work and never wait. The view sends a
  list of the bitmaps it wants, and anything no longer on that list is cancelled mid-page.
- For pages with fields the engine keeps the page without them. A keystroke copies the changed
  rectangle from there and draws the field on top, however slow the page itself is.
- `FileSource` reads the file in pieces when needed and lets go of it once it is in memory.
- `Theme` holds every colour of the interface and the style sheet made from them. Icons are drawn
  from code; `tools\make_icon.py` draws `app.ico`.
- `PdfView` does layout, painting and input in device pixels. Far zoom draws only the visible part.
- Saving appends the changes to a temporary copy, reads that back, and only then replaces the
  original, so a failure never damages it. Existing signatures stay intact.

## Author and license

PDFjord, a fast PDF viewer that fills in forms.
Copyright (C) 2026 Volodymyr Kuksynok

This program is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License, version 3, as published by the Free Software Foundation.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
[GNU General Public License](LICENSE) for more details.

PDFium and Qt keep their own licenses: see [third_party/NOTICE.txt](third_party/NOTICE.txt).
`build.ps1` puts all license texts into `dist`; keep them there when you pass the program on.
