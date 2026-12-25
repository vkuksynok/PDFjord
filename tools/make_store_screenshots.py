"""Takes the Microsoft Store screenshots into store/screenshots/<language>: python tools/make_store_screenshots.py [en uk ...]
Needs  .\\build.ps1 -Tests,  pypdf, pillow and Microsoft Edge, which turns the pages below into PDFs. The windows open on a
desktop nobody sees; window_test (store_pictures) fills them in and takes the pictures."""
import concurrent.futures as cf
import html
import json
import os
import shutil
import subprocess
import sys

from PIL import Image
from pypdf import PdfReader, PdfWriter
from pypdf.generic import (ArrayObject, BooleanObject, DictionaryObject, FloatObject, NameObject, NumberObject,
                           StreamObject, TextStringObject)

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
qt = os.environ.get("QT_KIT", r"C:\Qt\6.12.0\msvc2022_64")
edge = os.path.join(os.environ["ProgramFiles(x86)"], r"Microsoft\Edge\Application\msedge.exe")
work = os.path.join(root, "build", "store")
STORE = {"en": "en-us", "de": "de-de", "es": "es-es", "fr": "fr-fr", "pt": "pt-br", "uk": "uk-ua"}
WIDTH, HEIGHT = 595.28, 841.89  # A4 in points

# The people and places are made up.
FORM = {
    "en": dict(title="Cabin booking request", sub="Summer season 2027", guest="Guest", stay="Stay", extras="Extras", wishes="Wishes",
               name="Full name", mail="E-mail", city="City", country="Country", arrive="Arrival", leave="Departure",
               people="Number of guests", cabin="Cabin", checks=["Breakfast", "Rowing boat", "Bringing a dog", "Late arrival"],
               values=["Emma Larsen", "emma@example.com", "Bristol", "United Kingdom", "12 June 2027", "19 June 2027", "2 adults, 1 child", "By the water"],
               wish="A quiet place close to the shore, please. We arrive on the evening ferry and would like to have dinner in the cabin."),
    "de": dict(title="Buchungsanfrage für eine Hütte", sub="Sommersaison 2027", guest="Gast", stay="Aufenthalt", extras="Extras", wishes="Wünsche",
               name="Vor- und Nachname", mail="E-Mail", city="Ort", country="Land", arrive="Anreise", leave="Abreise",
               people="Anzahl der Gäste", cabin="Hütte", checks=["Frühstück", "Ruderboot", "Mit Hund", "Späte Anreise"],
               values=["Jonas Keller", "jonas@example.com", "Freiburg", "Deutschland", "12. Juni 2027", "19. Juni 2027", "2 Erwachsene, 1 Kind", "Direkt am Wasser"],
               wish="Bitte ein ruhiger Platz nahe am Ufer. Wir kommen mit der Abendfähre an und möchten in der Hütte zu Abend essen."),
    "es": dict(title="Solicitud de reserva de cabaña", sub="Temporada de verano 2027", guest="Huésped", stay="Estancia", extras="Extras", wishes="Deseos",
               name="Nombre y apellidos", mail="Correo electrónico", city="Ciudad", country="País", arrive="Llegada", leave="Salida",
               people="Número de huéspedes", cabin="Cabaña", checks=["Desayuno", "Bote de remos", "Viajamos con perro", "Llegada tardía"],
               values=["Lucía Moreno", "lucia@example.com", "Valencia", "España", "12 de junio de 2027", "19 de junio de 2027", "2 adultos, 1 niño", "Junto al agua"],
               wish="Un lugar tranquilo cerca de la orilla, por favor. Llegamos en el ferri de la tarde y nos gustaría cenar en la cabaña."),
    "fr": dict(title="Demande de réservation d’un chalet", sub="Saison d’été 2027", guest="Hôte", stay="Séjour", extras="Options", wishes="Souhaits",
               name="Nom et prénom", mail="E-mail", city="Ville", country="Pays", arrive="Arrivée", leave="Départ",
               people="Nombre de personnes", cabin="Chalet", checks=["Petit-déjeuner", "Barque", "Avec un chien", "Arrivée tardive"],
               values=["Camille Laurent", "camille@example.com", "Annecy", "France", "12 juin 2027", "19 juin 2027", "2 adultes, 1 enfant", "Au bord de l'eau"],
               wish="Un endroit calme près du rivage, s'il vous plaît. Nous arrivons par le ferry du soir et aimerions dîner au chalet."),
    "pt": dict(title="Pedido de reserva de cabana", sub="Temporada de verão 2027", guest="Hóspede", stay="Estadia", extras="Extras", wishes="Preferências",
               name="Nome completo", mail="E-mail", city="Cidade", country="País", arrive="Chegada", leave="Saída",
               people="Número de hóspedes", cabin="Cabana", checks=["Café da manhã", "Barco a remo", "Com cachorro", "Chegada tarde"],
               values=["Rafael Souza", "rafael@example.com", "Curitiba", "Brasil", "12 de junho de 2027", "19 de junho de 2027", "2 adultos, 1 criança", "À beira da água"],
               wish="Um lugar tranquilo perto da margem, por favor. Chegamos na balsa da noite e gostaríamos de jantar na cabana."),
    "uk": dict(title="Заявка на бронювання будиночка", sub="Літній сезон 2027", guest="Гість", stay="Проживання", extras="Додатково", wishes="Побажання",
               name="Ім’я та прізвище", mail="Електронна пошта", city="Місто", country="Країна", arrive="Приїзд", leave="Від’їзд",
               people="Кількість гостей", cabin="Будиночок", checks=["Сніданок", "Човен", "Із собакою", "Пізній приїзд"],
               values=["Олена Коваль", "olena@example.com", "Львів", "Україна", "12 червня 2027", "19 червня 2027", "2 дорослих, 1 дитина", "Біля води"],
               wish="Тихе місце ближче до берега, будь ласка. Приїдемо вечірнім поромом і хотіли б повечеряти в будиночку."),
}

# word is searched for on the second page; the first page does without it.
GUIDE = {
    "en": dict(title="Walking by the fjords", sub="A small guide for your first visit", word="trail",
               intro=["Steep mountains, still water and long summer evenings: a fjord is best seen on foot. This guide helps you to plan your first days, to pack the right things and to read the weather.",
                      "Take your time. The ferry runs all day, and the best view is often just behind the next bend."],
               marks=["Before you go", "What to pack", "Weather", "Choosing a trail", "Trails at a glance", "On the way", "Useful words", "Checklist"],
               text="Every trail starts at the ferry pier and is marked with blue dots. Choose a trail that fits the slowest walker in your group, and turn back in time if the clouds come down.",
               head=["Trail", "Length", "Time", "Level"], level=["easy", "medium", "hard"],
               rows=["Lake trail", "Waterfall trail", "Old farm trail", "Ridge trail"], end="The ridge trail is open from June to September. Ask at the pier whether the trail is dry."),
    "de": dict(title="Wandern am Fjord", sub="Ein kleiner Führer für den ersten Besuch", word="Weg",
               intro=["Steile Berge, stilles Wasser und lange Sommerabende: Einen Fjord erlebt man am besten zu Fuß. Dieser Führer hilft Ihnen, die ersten Tage zu planen, das Richtige einzupacken und das Wetter zu deuten.",
                      "Lassen Sie sich Zeit. Die Fähre fährt den ganzen Tag, und die schönste Aussicht liegt oft gleich hinter der nächsten Biegung."],
               marks=["Vor der Reise", "Was in den Rucksack gehört", "Wetter", "Den Weg wählen", "Alle Wege im Überblick", "Unterwegs", "Nützliche Wörter", "Checkliste"],
               text="Jeder Weg beginnt am Fähranleger und ist mit blauen Punkten markiert. Wählen Sie einen Weg, der zum Langsamsten in Ihrer Gruppe passt, und kehren Sie rechtzeitig um, wenn die Wolken sinken.",
               head=["Weg", "Länge", "Dauer", "Stufe"], level=["leicht", "mittel", "schwer"],
               rows=["Weg am See", "Weg zum Wasserfall", "Weg der alten Höfe", "Weg über den Grat"], end="Der Weg über den Grat ist von Juni bis September offen. Fragen Sie am Anleger, ob der Weg trocken ist."),
    "es": dict(title="A pie por los fiordos", sub="Una pequeña guía para la primera visita", word="sendero",
               intro=["Montañas escarpadas, aguas tranquilas y largas tardes de verano: un fiordo se disfruta mejor a pie. Esta guía te ayuda a planear los primeros días, a preparar la mochila y a entender el tiempo.",
                      "Tómatelo con calma. El ferri funciona todo el día, y la mejor vista suele estar justo detrás de la próxima curva."],
               marks=["Antes de salir", "Qué llevar", "El tiempo", "Elegir un sendero", "Senderos de un vistazo", "En camino", "Palabras útiles", "Lista de control"],
               text="Cada sendero empieza en el muelle del ferri y está marcado con puntos azules. Elige un sendero adecuado para la persona más lenta del grupo y vuelve a tiempo si bajan las nubes.",
               head=["Sendero", "Longitud", "Tiempo", "Nivel"], level=["fácil", "medio", "difícil"],
               rows=["Sendero del lago", "Sendero de la cascada", "Sendero de las granjas", "Sendero de la cresta"], end="El sendero de la cresta abre de junio a septiembre. Pregunta en el muelle si el sendero está seco."),
    "fr": dict(title="Les fjords à pied", sub="Un petit guide pour une première visite", word="sentier",
               intro=["Montagnes abruptes, eaux calmes et longues soirées d’été : c’est à pied qu’un fjord se découvre le mieux. Ce guide vous aide à préparer vos premiers jours, à remplir votre sac et à comprendre la météo.",
                      "Prenez votre temps. Le ferry circule toute la journée, et la plus belle vue se cache souvent derrière le prochain virage."],
               marks=["Avant de partir", "Que mettre dans son sac", "Météo", "Choisir un sentier", "Les sentiers en bref", "En chemin", "Mots utiles", "Liste de contrôle"],
               text="Chaque sentier part de l’embarcadère et est balisé par des points bleus. Choisissez un sentier adapté au marcheur le plus lent du groupe et faites demi-tour à temps si les nuages descendent.",
               head=["Sentier", "Longueur", "Durée", "Niveau"], level=["facile", "moyen", "difficile"],
               rows=["Sentier du lac", "Sentier de la cascade", "Sentier des vieilles fermes", "Sentier de la crête"], end="Le sentier de la crête est ouvert de juin à septembre. Demandez à l’embarcadère si le sentier est sec."),
    "pt": dict(title="A pé pelos fiordes", sub="Um pequeno guia para a primeira visita", word="trilha",
               intro=["Montanhas íngremes, águas calmas e longas tardes de verão: a melhor forma de ver um fiorde é a pé. Este guia ajuda você a planejar os primeiros dias, a arrumar a mochila e a entender o tempo.",
                      "Vá com calma. A balsa funciona o dia todo, e a melhor vista costuma estar logo depois da próxima curva."],
               marks=["Antes de ir", "O que levar", "O tempo", "Escolher uma trilha", "As trilhas em resumo", "No caminho", "Palavras úteis", "Lista de verificação"],
               text="Cada trilha começa no cais da balsa e é marcada com pontos azuis. Escolha uma trilha adequada à pessoa mais lenta do grupo e volte a tempo se as nuvens baixarem.",
               head=["Trilha", "Distância", "Tempo", "Nível"], level=["fácil", "médio", "difícil"],
               rows=["Trilha do lago", "Trilha da cachoeira", "Trilha das fazendas", "Trilha da crista"], end="A trilha da crista abre de junho a setembro. Pergunte no cais se a trilha está seca."),
    "uk": dict(title="Пішки над фіордами", sub="Невеликий путівник для першої подорожі", word="стежка", km="км",
               intro=["Круті гори, тиха вода й довгі літні вечори: фіорд найкраще побачити пішки. Цей путівник допоможе спланувати перші дні, зібрати наплічник і зрозуміти погоду.",
                      "Не поспішайте. Пором ходить увесь день, а найкращий краєвид часто чекає за наступним поворотом."],
               marks=["Перед дорогою", "Що взяти із собою", "Погода", "Яка стежка для вас", "Усі маршрути", "У дорозі", "Корисні слова", "Перевірний список"],
               text="Кожна стежка починається біля поромного причалу й позначена синіми крапками. Вам підходить та стежка, яку подолає найповільніший у групі. Якщо хмари опускаються, вчасно повертайтеся.",
               head=["Маршрут", "Довжина", "Час", "Рівень"], level=["легкий", "середній", "важкий"],
               rows=["Стежка до озера", "Стежка до водоспаду", "Стежка старих ферм", "Стежка хребтом"], end="Стежка хребтом відкрита з червня до вересня. Запитайте на причалі, чи стежка суха."),
}

STYLE = """@page{size:595.28pt 841.89pt;margin:0} *{box-sizing:border-box}
body{margin:0;font:11pt/1.5 'Segoe UI';color:#1d2b36} .p{position:relative;width:595.28pt;height:841.8pt;overflow:hidden;break-after:page}
.p>*{position:absolute} h1{margin:0;font-size:25pt;line-height:1.2} h2{margin:0;font-size:14pt;line-height:1.2;color:#0d9488}
.label{font-size:9pt;color:#52616b} table{border-collapse:collapse;width:499pt} td,th{text-align:left;padding:5.5pt 8pt;border-bottom:.7pt solid #d5dee3}
th{background:#142030;color:#fff;font-weight:600} p{margin:0 0 7pt}"""


def at(x, y, body, tag="div", extra=""):
    return f'<{tag} style="left:{x}pt;top:{y}pt;{extra}">{body}</{tag}>'


def form_page(t):
    e = html.escape
    page = ['<div class="p">', '<div style="left:0;top:0;width:100%;height:88pt;background:linear-gradient(#142030,#1c3346)"></div>',
            at(48, 22, e(t["title"]), "h1", "color:#fff"), at(48, 55, e(t["sub"]), "div", "color:#5eead4")]
    page += [at(48, y, e(t[k]), "h2") for k, y in (("guest", 106), ("stay", 236), ("extras", 366), ("wishes", 446))]
    for i, k in enumerate(("name", "mail", "city", "country", "arrive", "leave", "people", "cabin")):
        x, y = place(i)
        page.append(f'<div class="label" style="left:{x}pt;top:{y - 14}pt">{e(t[k])}</div>')
    for i, label in enumerate(t["checks"]):
        page.append(at(70 + i % 2 * 259, 390 + i // 2 * 24, e(label), "div", "line-height:14pt"))
    return "".join(page) + "</div>"


def place(i):
    return 48 + i % 2 * 259, (144, 192, 274, 322)[i // 2]


def guide_pages(t):
    e = html.escape
    waves = "".join(f'<path d="M{x} {y}q14 -7 28 0t28 0" fill="none" stroke="#ffffff" stroke-opacity=".45" stroke-width="2"/>'
                    for x, y in ((60, 188), (200, 197), (330, 187), (460, 196)))
    picture = ('<svg style="left:0;top:0" width="595.28pt" height="200pt" viewBox="0 8 595 200"><defs><linearGradient id="a" x2="0" y2="1">'
               '<stop stop-color="#bfe6f2"/><stop offset="1" stop-color="#eefaf8"/></linearGradient><linearGradient id="b" x2="0" y2="1">'
               '<stop stop-color="#2aa79b"/><stop offset="1" stop-color="#0c5f68"/></linearGradient></defs><rect width="595" height="236" fill="url(#a)"/>'
               '<circle cx="318" cy="62" r="17" fill="#fff"/><path d="M130 180L250 84L318 140L392 72L520 180z" fill="#9cc7cf"/>'
               '<path d="M0 180V70L62 30L128 92L170 78L262 180z" fill="#3f7f8c"/><path d="M62 30L38 46L56 58L70 50L88 55z" fill="#fff"/>'
               '<path d="M595 180V48L528 18L448 96L408 88L330 180z" fill="#2f6675"/><path d="M528 18L503 42L522 50L540 42L560 52L566 35z" fill="#fff"/>'
               f'<rect y="178" width="595" height="58" fill="url(#b)"/>{waves}</svg>')
    pages = ['<div class="p">' + picture + at(48, 214, e(t["title"]), "h1") + at(48, 246, e(t["sub"]), "div", "color:#0d9488;font-size:13pt")
             + at(48, 274, "".join(f"<p>{e(x)}</p>" for x in t["intro"]), "div", "width:499pt") + at(48, 404, e(t["marks"][0]), "h2") + "</div>"]
    km = t.get("km", "km")
    rows = zip(t["rows"], (f"{n} {km}" for n in (4, 7, 9, 14)), ("1:30", "2:45", "3:30", "6:00"), (0, 1, 1, 2))
    table = "<table><tr>" + "".join(f"<th>{e(x)}</th>" for x in t["head"]) + "</tr>" + "".join(
        f"<tr><td>{e(a)}</td><td>{b}</td><td>{c}</td><td>{e(t['level'][d])}</td></tr>" for a, b, c, d in rows) + "</table>"
    pages.append('<div class="p">' + at(48, 26, e(t["marks"][3]), "h2", "font-size:19pt") + at(48, 56, e(t["text"]), "div", "width:499pt")
                 + at(48, 116, table) + at(48, 262, e(t["end"]), "div", "width:499pt") + "</div>")
    pages += ['<div class="p">' + at(48, 40, e(t["marks"][i]), "h1") + at(48, 90, e(t["intro"][0]), "div", "width:499pt") + "</div>" for i in (1, 2, 5, 6, 7)]
    return "".join(pages)


def pdf(name, body):
    page, out = os.path.join(work, name + ".html"), os.path.join(work, name + ".pdf")
    with open(page, "w", encoding="utf-8") as f:
        f.write(f'<!DOCTYPE html><meta charset="utf-8"><title>{name}</title><style>{STYLE}</style>{body}')
    subprocess.run([edge, "--headless", "--disable-gpu", "--no-first-run", "--disable-extensions", "--no-pdf-header-footer",
                    "--user-data-dir=" + os.path.join(work, "edge", name), "--print-to-pdf=" + out, "file:///" + page.replace("\\", "/")],
                   check=True, capture_output=True, timeout=60)
    return out


def add_fields(source, target, t):
    w = PdfWriter(clone_from=source)
    page, N, T = w.pages[0], NameObject, TextStringObject
    font = w._add_object(DictionaryObject({N("/Type"): N("/Font"), N("/Subtype"): N("/Type1"), N("/BaseFont"): N("/Helvetica"),
                                           N("/Encoding"): N("/WinAnsiEncoding")}))
    fields, annots = ArrayObject(), ArrayObject()

    def field(name, x, y, width, height, **more):
        d = DictionaryObject({N("/Type"): N("/Annot"), N("/Subtype"): N("/Widget"), N("/F"): NumberObject(4), N("/T"): T(name),
                              N("/P"): page.indirect_reference, N("/DA"): T("/Helv 11 Tf 0.08 0.13 0.19 rg"),
                              N("/Rect"): ArrayObject(FloatObject(v) for v in (x, HEIGHT - y - height, x + width, HEIGHT - y)),
                              N("/MK"): DictionaryObject({N("/BC"): ArrayObject(FloatObject(v) for v in (.62, .7, .74))})})
        d.update({N("/" + k): v for k, v in more.items()})
        fields.append(w._add_object(d))
        annots.append(fields[-1])

    for i, value in enumerate(t["values"]):
        combo = i in (3, 6, 7)
        more = {"FT": N("/Ch"), "Ff": NumberObject(1 << 17), "Opt": ArrayObject([T(value)])} if combo else {"FT": N("/Tx")}
        if i:  # the name is typed for the picture
            more["V"] = T(value)
        field("f%d" % i, *place(i), 240, 23, **more)
    for i in range(4):
        states = DictionaryObject()
        for state, content in ("/Yes", b"q .05 .58 .53 RG 2 w 1 J 1 j 3 7.5 m 6 4 l 11.5 10.5 l S Q"), ("/Off", b""):
            s = StreamObject()
            s.set_data(content)
            s.update({N("/Type"): N("/XObject"), N("/Subtype"): N("/Form"), N("/BBox"): ArrayObject(NumberObject(v) for v in (0, 0, 14, 14))})
            box = b"q .62 .7 .74 RG .8 w .5 .5 13 13 re S Q "
            s.set_data(box + content)
            states[N(state)] = w._add_object(s)
        now = N("/Yes" if i in (0, 1) else "/Off")
        field("c%d" % i, 48 + i % 2 * 259, 390 + i // 2 * 24, 14, 14, FT=N("/Btn"), V=now, AS=now, AP=DictionaryObject({N("/N"): states}))
    field("wish", 48, 470, 499, 78, FT=N("/Tx"), Ff=NumberObject(4096))
    page[N("/Annots")] = annots
    w._root_object[N("/AcroForm")] = w._add_object(DictionaryObject({
        N("/Fields"): fields, N("/DA"): T("/Helv 11 Tf 0 g"), N("/NeedAppearances"): BooleanObject(True),
        N("/DR"): DictionaryObject({N("/Font"): DictionaryObject({N("/Helv"): font})})}))
    w.write(target)


def add_bookmarks(source, target, t):
    w = PdfWriter(clone_from=source)
    parent = None
    for i, page in enumerate((0, 2, 3, 1, 1, 4, 5, 6)):
        mark = w.add_outline_item(t["marks"][i], page, parent=parent if i in (1, 2, 4) else None)
        parent = mark if i in (0, 3) else parent
    w.write(target)


def pictures(lang):
    here = os.path.join(work, lang)
    folder, to = os.path.join(here, "Documents"), os.path.join(root, "store", "screenshots", STORE[lang])
    os.makedirs(folder)
    os.makedirs(to, exist_ok=True)
    add_fields(pdf(lang + "_form", form_page(FORM[lang])), os.path.join(folder, lang + "_form.pdf"), FORM[lang])
    add_bookmarks(pdf(lang + "_guide", guide_pages(GUIDE[lang])), os.path.join(folder, lang + "_guide.pdf"), GUIDE[lang])
    pages = len(PdfReader(os.path.join(folder, lang + "_guide.pdf")).pages)
    assert pages == 7, (lang, pages)
    with open(os.path.join(folder, lang + ".json"), "w", encoding="utf-8") as f:
        json.dump(dict(name=FORM[lang]["values"][0], wish=FORM[lang]["wish"], word=GUIDE[lang]["word"]), f)
    # The status bar shows the folder as it is given here.
    done = subprocess.run([sys.executable, os.path.join(root, "tests", "own_desktop.py"),
                           os.path.join(root, "build", "release", "window_test.exe"), "Documents", "Documents", "store_pictures"],
                          cwd=here, env=dict(env, PDFJORD_STORE=here), capture_output=True, timeout=100)
    if done.returncode:
        raise RuntimeError("%s: %s" % (lang, done.stdout.decode("utf-8", "replace") + done.stderr.decode("utf-8", "replace")))
    for n in range(1, 5):
        Image.open(os.path.join(here, f"{lang}_{n}.png")).convert("RGB").save(os.path.join(to, f"{n}.png"), optimize=True)


env = dict(os.environ, QT_QPA_PLATFORM="windows", QT_SCALE_FACTOR="1.5", QT_PLUGIN_PATH=qt + r"\plugins",
           PATH=os.pathsep.join([qt + r"\bin", root + r"\third_party\pdfium\bin", os.environ["PATH"]]))
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
with cf.ThreadPoolExecutor(3) as pool:
    list(pool.map(pictures, sys.argv[1:] or STORE))
shutil.rmtree(work, ignore_errors=True)
print("Ready:", os.path.join(root, "store", "screenshots"))
