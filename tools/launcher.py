"""User-facing Portal 2 VR Enriched launcher; deployment uses the shared backup installer."""

from pathlib import Path
import base64
import hashlib
import os
import subprocess
import sys
import threading
import tkinter as tk
import webbrowser
from tkinter import filedialog, font as tkfont, messagebox, ttk

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from tools import games, launcher_art as art, launcher_settings as settings, test_launcher_core as core
    from tools import full_gun_install, game_logo, launcher_update as update
    from tools.test_launcher import game_is_running
    from tools.launcher_paths import application_root, prepare_frozen_process
    from tools.steam_paths import find_game, find_installation
else:
    from . import games, launcher_art as art, launcher_settings as settings, test_launcher_core as core
    from . import full_gun_install, game_logo, launcher_update as update
    from .test_launcher import game_is_running
    from .launcher_paths import application_root, prepare_frozen_process
    from .steam_paths import find_game, find_installation


REPO = application_root()
PREFERENCES_PATH = REPO / "tools/.user-launcher-settings.json"
INSTALL_STATE_PATH = REPO / "tools/.launcher-state.json"
PROJECT_URL = "https://github.com/oxenar7/portal2-vr-enriched"
KOFI_URL = "https://ko-fi.com/oxenar7"
BG, CARD, FIELD, LINE, EDGE = "#14181f", "#1b2029", "#10141a", "#2b323d", "#3a4250"
TEXT, MUTED, BLUE, ORANGE, TINT = "#f1f3f6", "#8d96a5", "#4aa8ee", "#ff9a3c", "#17324a"
# Layout in 96-DPI pixels; Launcher.px scales them to the monitor.
WINDOW, MIN_SIZE, MARGIN, PAGES_TOP, FOOTER = (700, 624), (640, 544), 24, 150, 92
# The game picker starts right under the header; its footer holds the credits and Ko-fi.
PICKER_TOP, PICKER_FOOTER = 104, 134
# "Games" is the picker; the tabs are the pages of the game opened from it.
PAGES = ("Games", "Setup", "Settings", "Help")
TABS = PAGES[1:]
CREDITS = "Unofficial fan project, built on Gistix/portal2vr and mmadej20/portal2vr-ultimate"
# Settings are saved this long after the last change, so typing a number writes once.
SAVE_DELAY_MS = 400
# Settings whose value shows or hides other rows.
LAYOUT_KEYS = frozenset(key for item in settings.SETTINGS for key, _ in item.when)
BUTTON_STYLES = {
    "outline": {"normal": (BG, EDGE, TEXT), "hover": ("#252c37", "#4b5565", "#ffffff"),
                "pressed": ("#1c222b", "#4b5565", TEXT)},
    "primary": {"normal": (BLUE, BLUE, "#08131d"), "hover": ("#6fbdf6", "#6fbdf6", "#08131d"),
                "pressed": ("#3a90d3", "#3a90d3", "#08131d")},
    "link": {"normal": (None, None, MUTED), "hover": (None, None, TEXT), "pressed": (None, None, TEXT)},
    "link_accent": {"normal": (None, None, BLUE), "hover": (None, None, "#6fbdf6"), "pressed": (None, None, "#6fbdf6")},
}


def borderless_window(window):
    """Frameless window that keeps its taskbar button, minimizing and rounded corners.

    A native caption always draws maximize, greyed out, next to minimize; the only way
    to show just minimize and close is to draw them ourselves.
    """
    window.overrideredirect(True)
    if sys.platform != "win32":
        return
    import ctypes
    window.update_idletasks()
    hwnd, user32 = int(window.wm_frame(), 16), ctypes.windll.user32
    user32.SetWindowLongW(hwnd, -20, user32.GetWindowLongW(hwnd, -20) & ~0x80 | 0x40000)  # App window, not tool window.
    user32.SetWindowLongW(hwnd, -16, user32.GetWindowLongW(hwnd, -16) | 0x80000 | 0x20000)  # System menu, minimize box.
    try:
        for attribute, value in ((33, 2), (34, 0x0050423A)):  # Round corners, EDGE border.
            data = ctypes.c_int(value)
            ctypes.windll.dwmapi.DwmSetWindowAttribute(hwnd, attribute, ctypes.byref(data), ctypes.sizeof(data))
    except (AttributeError, OSError):
        pass


def dark_title_bar(window):
    """Windows 11 caption in the window colour; older systems keep the default."""
    if sys.platform != "win32":
        return
    try:
        import ctypes
        window.update_idletasks()  # The frame handle changes once Tk creates the wrapper.
        hwnd = int(window.wm_frame(), 16)
        for attribute, value in ((20, 1), (35, 0x001F1814), (36, 0x00F6F3F1)):
            data = ctypes.c_int(value)
            ctypes.windll.dwmapi.DwmSetWindowAttribute(hwnd, attribute, ctypes.byref(data), ctypes.sizeof(data))
    except (AttributeError, OSError, ValueError, tk.TclError):
        pass


def steam_logo(master, steam_exe: Path, app_id: str, width: int, height: int):
    """The game's logo from the Steam client's library cache, shrunk to fit; None without one.

    Steam keeps logo.png per app, in the app's folder or one of its subfolders on newer clients.
    """
    cache = Path(steam_exe).parent / "appcache" / "librarycache"
    try:
        candidates = [cache / app_id / "logo.png", *sorted((cache / app_id).glob("*/logo.png")),
                      cache / f"{app_id}_logo.png"]
    except OSError:
        return None
    for path in candidates:
        try:
            if not path.is_file():
                continue
            image = tk.PhotoImage(master=master, file=str(path))
        except (OSError, tk.TclError):
            continue
        small = fitted_logo(master, image, width, height)
        if small:
            return small
    return None


def menu_logo(master, install_dir: Path, game, width: int, height: int):
    """The logo of the game's own main menu, shrunk to fit; None without one we can read."""
    data = game_logo.menu_logo_png(install_dir, game.game_folder)
    if not data:
        return None
    try:
        image = tk.PhotoImage(master=master, data=base64.b64encode(data).decode("ascii"))
    except tk.TclError:
        return None
    return fitted_logo(master, image, width, height)


def fitted_logo(master, image, width: int, height: int):
    """The drawn part of a logo, shrunk to fit; None when it is all transparent."""
    # Some logos sit in a large transparent canvas; keep only the drawn part.
    step, xs, ys = 4, [], []
    for y in range(0, image.height(), step):
        for x in range(0, image.width(), step):
            if not image.transparency_get(x, y):
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    x0, y0 = max(0, min(xs) - step), max(0, min(ys) - step)
    x1, y1 = min(image.width(), max(xs) + step), min(image.height(), max(ys) + step)
    factor = max(1, -(-(x1 - x0) // width), -(-(y1 - y0) // height))
    small = tk.PhotoImage(master=master)
    small.tk.call(small, "copy", image, "-from", x0, y0, x1, y1, "-subsample", factor, factor)
    return small


class CanvasButton:
    """Button drawn on a canvas; its rounded face blends into the surface behind it."""

    def __init__(self, app, canvas, text, command, style="outline", surface=BG, group=None):
        self.app, self.canvas, self.text, self.command = app, canvas, text, command
        self.style, self.surface, self.group = style, surface, group
        self.tag, self.box, self.state, self.face = f"button{id(self)}", None, "normal", None
        app.buttons.append(self)
        canvas.tag_bind(self.tag, "<Enter>", lambda _: self._set("hover"))
        canvas.tag_bind(self.tag, "<Leave>", lambda _: self._set("normal"))
        canvas.tag_bind(self.tag, "<ButtonPress-1>", lambda _: self._set("pressed"))
        canvas.tag_bind(self.tag, "<ButtonRelease-1>", self._release)

    @property
    def height(self):
        return self.app.px(34)

    @property
    def is_link(self):
        return self.style.startswith("link")

    def width(self):
        text = self.app.fonts["link" if self.is_link else "button"].measure(self.text)
        return text + (0 if self.is_link else self.app.px(28))

    def draw(self, x, y, width=None):
        c = self.canvas
        c.delete(self.tag)
        w, h = width or self.width(), self.height
        self.box = (x, y, x + w, y + h)
        tags = (self.tag, "layout", self.group) if self.group else (self.tag, "layout")
        if self.is_link:
            # Canvas text only reacts on its glyphs, so links get an invisible hit area.
            self.face = None
            c.create_rectangle(*self.box, fill=self.surface, outline="", tags=tags)
        else:
            self.face = c.create_image(x, y, anchor="nw", tags=tags)
        self.label = c.create_text(x + w // 2, y + h // 2, text=self.text, tags=tags)
        self.paint()

    def paint(self):
        if not self.box:
            return
        c, app = self.canvas, self.app
        fill, outline, text = BUTTON_STYLES[self.style][self.state]
        if self.face:
            size = (self.box[2] - self.box[0], self.box[3] - self.box[1])
            c.itemconfigure(self.face, image=app.box(size, app.px(8), fill, outline, self.surface))
        font = "link_hover" if self.is_link and self.state != "normal" else \
            "link" if self.is_link else "button"
        c.itemconfigure(self.label, fill=text, font=app.fonts[font])

    def _set(self, state):
        self.state = state
        self.canvas.configure(cursor="" if state == "normal" else "hand2")
        self.paint()

    def _release(self, event):
        x, y = self.canvas.canvasx(event.x), self.canvas.canvasy(event.y)
        inside = self.box and self.box[0] <= x < self.box[2] and self.box[1] <= y < self.box[3]
        self._set("hover" if inside else "normal")
        if inside:
            self.command()

    def invoke(self):
        self.command()


class CaptionButton(CanvasButton):
    """Minimize or close glyph in the corner of the borderless window."""

    def __init__(self, app, glyph, command, hover):
        super().__init__(app, app.canvas, glyph, command)
        self.hover = hover

    @property
    def height(self):
        return self.app.px(30)

    def width(self):
        return self.app.px(46)

    def draw(self, x, y, width=None):
        c, tags = self.canvas, (self.tag, "layout")
        c.delete(self.tag)
        self.box = (x, y, x + self.width(), y + self.height)
        self.face = c.create_rectangle(*self.box, outline="", tags=tags)
        self.label = c.create_text(x + self.width() // 2, y + self.height // 2, text=self.text,
                                   font=self.app.fonts["caption"], tags=tags)
        self.paint()

    def paint(self):
        if self.box:
            active = self.state != "normal"
            self.canvas.itemconfigure(self.face, fill=self.hover if active else BG)
            self.canvas.itemconfigure(self.label, fill="#ffffff" if active else MUTED)


class Toggle:
    """Pill switch for a two-value setting such as "false"/"true"."""

    def __init__(self, app, canvas, var, values, surface=CARD, group=None):
        self.app, self.canvas, self.var, (self.off, self.on) = app, canvas, var, values
        self.surface, self.group = surface, group
        self.tag, self.items, self.hover = f"toggle{id(self)}", None, False
        self.width, self.height = app.px(40), app.px(22)
        canvas.tag_bind(self.tag, "<ButtonRelease-1>", lambda _: self.flip())
        canvas.tag_bind(self.tag, "<Enter>", lambda _: self._hover(True))
        canvas.tag_bind(self.tag, "<Leave>", lambda _: self._hover(False))
        var.trace_add("write", lambda *_: self.paint())

    def flip(self):
        self.var.set(self.off if self.var.get() == self.on else self.on)

    def draw(self, x, y):
        c = self.canvas
        tags = (self.tag, "layout", self.group) if self.group else (self.tag, "layout")
        c.delete(self.tag)
        self.origin = (x, y)
        self.items = (c.create_image(x, y, anchor="nw", tags=tags), c.create_image(x, y, anchor="nw", tags=tags))
        self.paint()

    @property
    def shown(self):
        return self.items is not None

    def hide(self):
        self.canvas.delete(self.tag)
        self.items = None

    def paint(self):
        if not self.items or not self.canvas.winfo_exists():
            return
        c, app, on = self.canvas, self.app, self.var.get() == self.on
        track, knob = self.items
        x, y = self.origin
        inset, size = app.px(3), self.height - 2 * app.px(3)
        fill = BLUE if on else "#39414e" if self.hover else "#2c333e"
        c.itemconfigure(track, image=app.box((self.width, self.height), self.height // 2, fill, fill, self.surface))
        c.itemconfigure(knob, image=app.box((size, size), size // 2, "#ffffff", "#ffffff", fill))
        c.coords(knob, x + (self.width - inset - size if on else inset), y + inset)

    def _hover(self, hover):
        self.hover = hover
        self.canvas.configure(cursor="hand2" if hover else "")
        self.paint()


class Field:
    """Borderless entry or combobox sitting inside a rounded box that shows its focus."""

    def __init__(self, app, canvas, widget):
        self.app, self.canvas, self.widget, self.size, self.shown = app, canvas, widget, None, False
        self.face = canvas.create_image(0, 0, anchor="nw", tags="field")
        self.window = canvas.create_window(0, 0, anchor="nw", window=widget)
        widget.bind("<FocusIn>", lambda _: self.paint(True), add="+")
        widget.bind("<FocusOut>", lambda _: self.paint(False), add="+")

    def draw(self, x, y, width, height):
        c, inset = self.canvas, self.app.px(6)
        self.size, self.shown = (width, height), True
        c.coords(self.face, x, y)
        c.coords(self.window, x + inset, y + self.app.px(3))
        c.itemconfigure(self.window, width=width - 2 * inset, height=height - 2 * self.app.px(3), state="normal")
        c.itemconfigure(self.face, state="normal")
        self.paint(False)

    def hide(self):
        self.shown = False
        self.canvas.itemconfigure(self.window, state="hidden")
        self.canvas.itemconfigure(self.face, state="hidden")

    def paint(self, focused):
        if self.size:
            self.canvas.itemconfigure(self.face, image=self.app.box(
                self.size, self.app.px(7), FIELD, BLUE if focused else EDGE, CARD))


class Page:
    """Scrolling page body below the tabs."""

    def __init__(self, app):
        self.app, self.layout, self.box, self.visible = app, None, None, False
        self.width = self.height = self.content = 0
        self.canvas = tk.Canvas(app.canvas, bg=BG, bd=0, highlightthickness=0, yscrollincrement=app.px(24))
        self.scrollbar = ttk.Scrollbar(app.canvas, orient="vertical", command=self.scroll,
                                       style="Launcher.Vertical.TScrollbar")
        self.canvas.configure(yscrollcommand=self.scrollbar.set)
        self.bind_wheel(self.canvas)

    def bind_wheel(self, widget):
        # Widget bindings also keep comboboxes from cycling values while the page scrolls.
        widget.bind("<MouseWheel>", self._wheel)

    def _wheel(self, event):
        if self.content > self.height:
            self.scroll("scroll", (-2 if event.delta > 0 else 2) * max(1, abs(event.delta) // 120), "units")
        return "break"

    def scroll(self, *args):
        self.canvas.yview(*args)

    def place(self, box, visible):
        self.box = box
        width = box[2] - box[0]
        self.height = box[3] - box[1]
        if width != self.width:
            self.width = width
            self.content = self.layout(self, width)
        self.show(visible)

    def relayout(self):
        if self.box:
            self.content = self.layout(self, self.width)
            self.show(self.visible)

    def show(self, visible):
        self.visible = visible
        if not self.box:
            return
        px, (x0, y0, x1, y1) = self.app.px, self.box
        self.canvas.configure(scrollregion=(0, 0, self.width, max(self.content, self.height)))
        if visible:
            self.canvas.place(x=x0, y=y0, width=x1 - x0, height=y1 - y0)
        else:
            self.canvas.place_forget()
        if visible and self.content > self.height:
            self.scrollbar.place(x=x1 + px(8), y=y0, width=px(7), height=self.height)
            self.scrollbar.lift()
        else:
            self.scrollbar.place_forget()
        self.canvas.yview_moveto(self.canvas.yview()[0])


class Launcher:
    """Two screens: a picker with one card per game, and the page of the game picked there.

    Every game keeps its own settings (settings.load_game_settings). The page's settings rows
    show the open game's values; Play in VR installs them in that game and starts it.
    """

    def __init__(self, root: tk.Tk, repo: Path = REPO,
                 preferences_path: Path = PREFERENCES_PATH,
                 install_state_path: Path = INSTALL_STATE_PATH, find_paths=None, check_updates=False,
                 game_settings_path: Path | None = None):
        self.root, self.repo = root, repo
        self.update_release = self.update_button = None
        self.version = update.current_version(repo)
        self._updating = False
        self.preferences_path, self.install_state_path = preferences_path, install_state_path
        self.game_settings_path = Path(game_settings_path or settings.game_settings_path(preferences_path))
        legacy = core.load_state(install_state_path)
        prefs = settings.load_preferences(preferences_path, legacy)
        self.game_values = settings.load_game_settings(self.game_settings_path, prefs,
                                                       from_file=Path(preferences_path).exists())
        # Missing or stale paths are filled in from Steam's own records. They count as the
        # saved paths, so a first start writes nothing; the next save stores them.
        found = ""
        if find_paths:
            try:
                game_dir, steam_exe = find_paths(prefs["game_dir"], prefs["steam_exe"])
            except (OSError, ValueError):
                game_dir, steam_exe = prefs["game_dir"], prefs["steam_exe"]
            names = [name for name, old, new in (("Portal 2", prefs["game_dir"], game_dir),
                                                  ("Steam", prefs["steam_exe"], steam_exe)) if old != new]
            if names:
                prefs = {**prefs, "game_dir": game_dir, "steam_exe": steam_exe}
                found = f"Found {' and '.join(names)} automatically."
        self.game_var = tk.StringVar(root, prefs["game_dir"])
        self.steam_var = tk.StringVar(root, prefs["steam_exe"])
        # The game in game_dir: the preferences file carries its values for older launchers.
        self.shared = games.detect(Path(prefs["game_dir"]))
        # The game whose page is open, or was last; the picker shows first either way.
        self.selected = self.shared
        self.folders = self._find_folders(prefs)
        self.taken = {key: dict(values) for key, values in prefs.get("ingame_taken", {}).items()}
        self.ingame, self.import_note = {}, ""
        self._sources = None
        self.install_info = self._read_installs()
        self.installed = self.install_info[self.selected.key][0]
        values = self.game_values[self.selected.key]
        self.vars = {item.key: tk.StringVar(root, values[item.key]) for item in settings.SETTINGS}
        self.advanced_var = tk.StringVar(root, "0")
        self.status_var = tk.StringVar(root, found)
        self.status_error = self._next_error = False
        self.invalid, self.logos, self._save_job, self._announce = False, {}, None, False
        self.subtitle = None
        self._quiet = True  # No autosave or linked changes while the window is built.
        self.saved = self._snapshot()
        self.root.title("Portal 2 VR Enriched Launcher")
        self.scale = max(1.0, root.winfo_fpixels("1i") / 96)
        # Fixed size: nothing here needs to grow, and small screens get a smaller
        # window whose pages scroll.
        screen_width, screen_height = root.winfo_screenwidth(), root.winfo_screenheight()
        width = self.px(max(MIN_SIZE[0], min(WINDOW[0], round(screen_width / self.scale) - 80)))
        height = self.px(max(MIN_SIZE[1], min(WINDOW[1], round(screen_height / self.scale) - 120)))
        self.root.geometry(f"{width}x{height}+{max(0, (screen_width - width) // 2)}"
                           f"+{max(0, (screen_height - height) // 2 - self.px(20))}")
        self.root.resizable(False, False)
        self.root.configure(bg=BG)
        if art.ICON.is_file():
            try:
                self.root.iconbitmap(default=str(art.ICON))
            except tk.TclError:
                pass
        self._fonts()
        self._theme()
        self._build(width, height)
        for key, var in self.vars.items():
            var.trace_add("write", lambda *_, key=key: self._setting_changed(key))
        self.game_var.trace_add("write", self._game_changed)
        self.steam_var.trace_add("write", self._steam_changed)
        self.advanced_var.trace_add("write", lambda *_: self.pages["Settings"].relayout())
        self.status_var.trace_add("write", self._status_changed)
        self._quiet = False
        # Options > VR changes made in each game become that game's settings.
        if self._import_all():
            self.save(announce=False)
        self._changed()
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        if check_updates:
            self._start_update_check()

    def px(self, value):
        return round(value * self.scale)

    def box(self, size, radius, fill, outline=None, background=BG):
        key = (size, radius, fill, outline, background)
        if key not in self.boxes:
            self.boxes[key] = art.rounded_box(self.root, size, radius, fill, outline or fill, background, self.px(1))
        return self.boxes[key]

    def _fonts(self):
        body, strong = "Segoe UI", "Segoe UI Semibold"
        spec = {"title": (strong, 20), "subtitle": (body, 13), "tab": (strong, 14), "card": (strong, 15),
                "heading": (strong, 18), "detail": (body, 13), "button": (strong, 13), "link": (body, 13),
                "group": (strong, 13), "row": (body, 14), "help": (body, 12), "entry": (body, 13),
                "status": (body, 12), "badge": (strong, 12), "chevron": (body, 24),
                "check": ("Segoe UI Symbol", 15), "caption": ("Segoe MDL2 Assets", 10)}
        self.fonts = {name: tkfont.Font(self.root, family=family, size=-self.px(size))
                      for name, (family, size) in spec.items()}
        self.fonts["link_hover"] = tkfont.Font(self.root, family=body, size=-self.px(13), underline=True)
        self.fonts["credit"] = tkfont.Font(self.root, family=body, size=-self.px(12), slant="italic")

    def _theme(self):
        px = self.px
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure(".", background=BG, foreground=TEXT, font=("Segoe UI", 10))
        field = dict(fieldbackground=FIELD, background=FIELD, foreground=TEXT, insertcolor=TEXT, bordercolor=FIELD,
                     lightcolor=FIELD, darkcolor=FIELD, padding=(px(2), px(1)))
        style.configure("Launcher.TEntry", **field)
        style.configure("Launcher.TCombobox", **field, arrowcolor=MUTED, arrowsize=px(11),
                        selectbackground=FIELD, selectforeground=TEXT)
        style.map("Launcher.TCombobox", fieldbackground=[("readonly", FIELD)], foreground=[("readonly", TEXT)],
                  background=[("readonly", FIELD)], arrowcolor=[("active", TEXT)],
                  bordercolor=[("focus", FIELD)], lightcolor=[("focus", FIELD)], darkcolor=[("focus", FIELD)],
                  selectbackground=[("readonly", FIELD)], selectforeground=[("readonly", TEXT)])
        style.map("Launcher.TEntry", bordercolor=[("focus", FIELD)], lightcolor=[("focus", FIELD)],
                  darkcolor=[("focus", FIELD)])
        style.layout("Launcher.Vertical.TScrollbar", [("Vertical.Scrollbar.trough", {"sticky": "ns", "children": [
            ("Vertical.Scrollbar.thumb", {"expand": "1", "sticky": "nswe"})]})])
        style.configure("Launcher.Vertical.TScrollbar", troughcolor=BG, background=EDGE, bordercolor=BG,
                        lightcolor=EDGE, darkcolor=EDGE, gripcount=0)
        style.map("Launcher.Vertical.TScrollbar", background=[("active", "#4b5565")])
        style.configure("ComboboxPopdownFrame", background=FIELD, bordercolor=EDGE, lightcolor=FIELD, darkcolor=FIELD,
                        relief="solid", borderwidth=1)
        for option, value in (("background", FIELD), ("foreground", TEXT), ("selectBackground", "#24557d"),
                              ("selectForeground", "#ffffff"), ("font", self.fonts["entry"]), ("borderWidth", 0)):
            self.root.option_add(f"*TCombobox*Listbox.{option}", value)

    # ----- Window ---------------------------------------------------------------------------

    def _build(self, width, height):
        self.boxes, self.buttons, self.size, self.current, self.tab_hover = {}, [], None, PAGES[0], None
        self.card_items = {}
        logo = min(art.LOGO_SIZES, key=lambda size: abs(size - self.px(44)))
        self.logo = tk.PhotoImage(master=self.root, file=str(art.ASSETS / f"launcher_logo_{logo}.png"))
        self.canvas = tk.Canvas(self.root, bg=BG, bd=0, highlightthickness=0, width=width, height=height)
        self.canvas.pack(fill="both", expand=True)
        for name in TABS:
            tag = f"tab:{name}"
            self.canvas.tag_bind(tag, "<Enter>", lambda _, name=name: self._hover_tab(name))
            self.canvas.tag_bind(tag, "<Leave>", lambda _: self._hover_tab(None))
            self.canvas.tag_bind(tag, "<ButtonRelease-1>", lambda _, name=name: self.show_page(name))
        self.pages = {name: Page(self) for name in PAGES}
        self._build_games(self.pages["Games"])
        self._build_setup(self.pages["Setup"])
        self._build_settings(self.pages["Settings"])
        self._build_help(self.pages["Help"])
        self.canvas.tag_bind("drag", "<ButtonPress-1>", self._drag_start)
        self.canvas.tag_bind("drag", "<B1-Motion>", self._drag)
        self.minimize_button = CaptionButton(self, "", self.minimize, "#252c37")
        self.close_button = CaptionButton(self, "", self.close, "#c42b1c")
        self.back_button = CanvasButton(self, self.canvas, "‹  Games", self.show_games, group="screen:game")
        self.launch_button = CanvasButton(self, self.canvas, "Play in VR", self.launch, "primary", group="screen:game")
        self.reset_button = CanvasButton(self, self.canvas, "Restore recommended", self.reset_recommended,
                                         group="footer:Settings")
        self.copy_button = CanvasButton(self, self.canvas, "Copy to all games", self.copy_to_all_games,
                                        group="footer:Settings")
        self.advanced_toggle = Toggle(self, self.canvas, self.advanced_var, ("0", "1"), BG, "footer:Settings")
        self.canvas.tag_bind("advanced_label", "<ButtonRelease-1>", lambda _: self.advanced_toggle.flip())
        self.kofi_button = CanvasButton(self, self.canvas, "Support the mod on Ko-fi", lambda: self.open_url(KOFI_URL),
                                        group="footer:Games")
        self.canvas.bind("<Configure>", lambda event: self._relayout(event.width, event.height))
        # A save still waiting when the window goes would run against a destroyed window.
        self.canvas.bind("<Destroy>", lambda _: self._cancel_save(), add="+")
        self._relayout(width, height)

    def _relayout(self, width, height):
        px = self.px
        if (width, height) == self.size or width < px(200) or height < px(200):
            return
        self.size = (width, height)
        c, margin, drag = self.canvas, px(MARGIN), ("layout", "drag")
        c.delete("layout")
        c.create_rectangle(0, 0, width, px(96), fill=BG, outline="", tags=drag)
        self.strip = art.accent_strip(self.root, width, px(2), BG)
        c.create_image(0, 0, anchor="nw", image=self.strip, tags=drag)
        self.close_button.draw(width - self.close_button.width(), px(2))
        self.minimize_button.draw(width - 2 * self.close_button.width(), px(2))
        # The picker's header names the mod; a game's page names the game.
        picker = (*drag, "screen:games")
        c.create_image(margin + px(22), px(64), image=self.logo, tags=picker)
        c.create_text(margin + px(56), px(41), text="Portal 2 VR Enriched", anchor="nw", font=self.fonts["title"],
                      fill=TEXT, tags=picker)
        c.create_text(margin + px(56), px(68), anchor="nw", font=self.fonts["subtitle"], fill=MUTED, tags=picker,
                      text=f"Version {self.version[1:]}" if self.version else "Running from the source folder")
        self.back_button.draw(margin, px(47))
        launch_width = self.launch_button.width() + px(16)
        self.launch_button.draw(width - margin - launch_width, px(47), launch_width)
        self._draw_game_header()
        self._draw_update()
        self._draw_tabs(margin, px(100))
        self._draw_footer()
        for name, page in self.pages.items():
            # Only Settings has footer controls; Setup and Help reach down to the status line.
            top = px(PICKER_TOP if name == "Games" else PAGES_TOP)
            bottom = height - px(PICKER_FOOTER if name == "Games" else FOOTER if name == "Settings" else FOOTER - 36)
            page.place((margin, top, width - margin, bottom), name == self.current)
        self._show_screen()

    def _draw_game_header(self):
        """Back to the picker, the open game's logo, name and state, and Play in VR."""
        c, px = self.canvas, self.px
        c.delete("gamehead")
        if not self.size:
            return
        tags = ("layout", "drag", "screen:game", "gamehead")
        state = "hidden" if self.current == "Games" else "normal"
        x = self.back_button.box[2] + px(14)
        logo = self._logo(self.selected, px(76), px(38))
        if logo:
            c.create_image(x, px(41), anchor="nw", image=self.box((px(84), px(46)), px(8), FIELD), tags=tags,
                           state=state)
            c.create_image(x + px(42), px(64), image=logo, tags=tags, state=state)
            x += px(98)
        right = self.launch_button.box[0] - px(16)
        c.create_text(x, px(39), text=self._elide(self.selected.name, "title", right - x), anchor="nw",
                      font=self.fonts["title"], fill=TEXT, tags=tags, state=state)
        self.subtitle = c.create_text(x, px(68), anchor="nw", font=self.fonts["subtitle"], tags=tags, state=state)
        self._paint_header()

    def _draw_tabs(self, x, y):
        c, px, height, pad = self.canvas, self.px, self.px(38), self.px(4)
        tags = ("layout", "screen:game")
        widths = [self.fonts["tab"].measure(name) + px(36) for name in TABS]
        c.create_image(x, y, anchor="nw", image=self.box((sum(widths) + 2 * pad, height), px(10), BG, LINE), tags=tags)
        boxes, cursor = {}, x + pad
        for name, width in zip(TABS, widths):
            boxes[name] = (cursor, y + pad, cursor + width, y + height - pad)
            c.create_rectangle(*boxes[name], fill=BG, outline="", tags=(*tags, f"tab:{name}"))
            cursor += width
        self.tab_pill = c.create_image(0, 0, anchor="nw", tags=tags)
        self.tabs = {name: (box, c.create_text((box[0] + box[2]) // 2, (box[1] + box[3]) // 2, text=name,
                                               font=self.fonts["tab"], tags=(*tags, f"tab:{name}")))
                     for name, box in boxes.items()}
        self._paint_tabs()

    def _paint_tabs(self):
        c = self.canvas
        for name, (box, label) in self.tabs.items():
            c.itemconfigure(label, fill=TEXT if name in (self.current, self.tab_hover) else MUTED)
            if name == self.current:
                size = (box[2] - box[0], box[3] - box[1])
                c.coords(self.tab_pill, box[0], box[1])
                c.itemconfigure(self.tab_pill, image=self.box(size, self.px(7), "#262c36"))

    def _hover_tab(self, name):
        self.tab_hover = name
        self.canvas.configure(cursor="hand2" if name and name != self.current else "")
        self._paint_tabs()

    def _drag_start(self, event):
        self.drag_offset = (event.x_root - self.root.winfo_x(), event.y_root - self.root.winfo_y())

    def _drag(self, event):
        self.root.geometry(f"+{event.x_root - self.drag_offset[0]}+{event.y_root - self.drag_offset[1]}")

    def minimize(self):
        # Tk refuses to iconify a window without a native frame.
        import ctypes
        ctypes.windll.user32.ShowWindow(int(self.root.wm_frame(), 16), 6)

    def show_page(self, name):
        self.current = name
        for page_name, page in self.pages.items():
            page.show(page_name == name)
        # A page hidden under the pointer never receives its <Leave>.
        for button in self.buttons:
            if button.state != "normal":
                button._set("normal")
        self.canvas.configure(cursor="")
        self._paint_tabs()
        self._show_screen()

    def show_games(self):
        """Back to the picker. An invalid value left on the game's page goes back first."""
        self._settle()
        self.pages["Games"].relayout()
        self.show_page("Games")

    def show_game(self, game):
        """Open a game's page: its folder, install and settings; Play in VR starts it."""
        self.pages["Games"].canvas.configure(cursor="")
        folder, note = self.folders.get(game.key, ""), ""
        if not self._holds(folder, game):
            folder = self._lookup(game)
            if folder:
                self.folders[game.key] = folder
                note = f"Found {game.name} in your Steam library."
        self.import_note = ""
        self._select(game)
        self.show_page("Setup")
        if not folder:
            note = f"{game.name} was not found in your Steam libraries. Install it from Steam, or use Locate folder."
        note = " ".join(filter(None, (note, self.import_note)))
        if note:
            self.status_var.set(note)

    def _draw_footer(self):
        c, px, (width, height) = self.canvas, self.px, self.size
        y = height - px(FOOTER) + px(12)
        self.reset_button.draw(px(MARGIN), y)
        self.copy_button.draw(px(MARGIN) + self.reset_button.width() + px(8), y)
        toggle = self.advanced_toggle
        x = width - px(MARGIN) - toggle.width
        toggle.draw(x, y + (px(34) - toggle.height) // 2)
        label = c.create_text(x - px(12), y + px(17), text="Advanced settings", anchor="e", font=self.fonts["row"],
                              fill=TEXT, tags=("layout", "footer:Settings", "advanced_label"))
        # The label's whole box flips the switch, not only its glyphs.
        c.tag_lower(c.create_rectangle(*c.bbox(label), fill=BG, outline="",
                                       tags=("layout", "footer:Settings", "advanced_label")))
        # The picker ends with the credits and the Ko-fi link, above the status line.
        c.create_text(width // 2, height - px(124), text=CREDITS, anchor="n", font=self.fonts["credit"], fill=MUTED,
                      width=width - 2 * px(MARGIN), justify="center", tags=("layout", "footer:Games"))
        kofi = self.kofi_button.width() + px(16)
        self.kofi_button.draw((width - kofi) // 2, height - px(96), kofi)
        self._draw_status()

    def _show_screen(self):
        """Show the header, tabs and footer of the current page; hide the others'."""
        c, picker = self.canvas, self.current == "Games"
        for name in PAGES:
            c.itemconfigure(f"footer:{name}", state="normal" if name == self.current else "hidden")
        c.itemconfigure("screen:games", state="normal" if picker else "hidden")
        c.itemconfigure("screen:game", state="hidden" if picker else "normal")

    def _status_changed(self, *_):
        self.status_error, self._next_error = self._next_error, False
        self._draw_status()

    def _draw_status(self):
        c, px = self.canvas, self.px
        c.delete("status")
        if not self.size:
            return
        width, height = self.size
        full = self.status_var.get()
        item = c.create_text(width // 2, height - px(40), text=full, anchor="n", justify="center",
                             width=width - 2 * px(MARGIN), font=self.fonts["status"],
                             fill=ORANGE if self.status_error else MUTED, tags="status")
        # Long messages are cut to fit; errors are also shown in a dialog.
        length = len(full)
        while length > 24 and c.bbox(item)[3] > height - px(4):
            length = int(length * .85)
            c.itemconfigure(item, text=full[:length].rstrip() + "…")

    def _paint_header(self):
        if self.subtitle is None:
            return
        installed, current = self.install_info.get(self.selected.key, (False, True))
        game_found, steam_found = self._paths_found()
        text, color = ("A setting needs attention", ORANGE) if self.invalid else \
            ("Not found on this PC: choose its folder", ORANGE) if not game_found else \
            ("Steam not found: choose steam.exe", ORANGE) if not steam_found else \
            ("Ready to play  •  Play in VR updates the mod", MUTED) if installed and not current else \
            ("Ready to play", MUTED) if installed else \
            ("The mod installs when you play", MUTED)
        self.canvas.itemconfigure(self.subtitle, text=text, fill=color)

    # ----- Drawing helpers ------------------------------------------------------------------

    def _elide(self, text, font, width):
        """Cut the middle of a long path so both of its ends stay readable."""
        font = self.fonts[font]
        if font.measure(text) <= width:
            return text
        keep = len(text) // 2
        while keep > 4 and font.measure(text[:keep] + "…" + text[-keep:]) > width:
            keep -= 1
        return text[:keep] + "…" + text[-keep:]

    def _text(self, canvas, x, y, right, text, font, fill, tags=()):
        item = canvas.create_text(x, y, text=text, anchor="nw", width=max(1, right - x), font=self.fonts[font],
                                  fill=fill, tags=("layout", "row", *tags))
        return canvas.bbox(item)[3]

    def _card(self, canvas, top, bottom, width, outline=LINE, tags=(), fill=CARD):
        item = canvas.create_image(0, top, anchor="nw", tags=("layout", *tags),
                                   image=self.box((width, bottom - top), self.px(10), fill, outline))
        canvas.tag_lower(item)
        return item

    def _mark(self, canvas, x, y, state, tags=()):
        """Round status mark: blue check when ready, orange when it needs the user, empty otherwise."""
        size = self.px(28)
        fill, outline, glyph, color = {"ok": (TINT, "#27557c", "✓", BLUE), "warn": ("#3a2a18", "#6b4a23", "!", ORANGE),
                                       "idle": (CARD, EDGE, "", MUTED)}[state]
        canvas.create_image(x, y, anchor="nw", image=self.box((size, size), size // 2, fill, outline, CARD),
                            tags=("layout", *tags))
        canvas.create_text(x + size // 2, y + size // 2, text=glyph, font=self.fonts["check"], fill=color,
                           tags=("layout", *tags))

    def _setup_card(self, canvas, y, width, state, title, detail, buttons=(), path=False):
        px, pad = self.px, self.px(16)
        text_x, right = pad + px(42), width - pad
        for button in buttons:
            right -= button.width() + px(8)
        right -= px(4)
        if path:
            detail = self._elide(detail, "detail", right - text_x)
        title_item = canvas.create_text(text_x, y + px(15), text=title, anchor="nw", font=self.fonts["card"], fill=TEXT,
                                        tags="layout")
        bottom = self._text(canvas, text_x, canvas.bbox(title_item)[3] + px(2), right, detail, "detail", MUTED) + px(15)
        bottom = max(bottom, y + px(70))
        center = (y + bottom) // 2
        self._mark(canvas, pad, center - px(14), state)
        x = width - pad
        for button in reversed(buttons):
            x -= button.width()
            button.draw(x, center - button.height // 2)
            x -= px(8)
        self._card(canvas, y, bottom, width)
        return bottom + px(10)

    # ----- Game picker ----------------------------------------------------------------------

    def _build_games(self, page):
        c = page.canvas
        for game in games.KNOWN:
            tag = f"card:{game.key}"
            c.tag_bind(tag, "<Enter>", lambda _, game=game: self._hover_card(game, True))
            c.tag_bind(tag, "<Leave>", lambda _, game=game: self._hover_card(game, False))
            c.tag_bind(tag, "<ButtonRelease-1>", lambda _, game=game: self._card_clicked(game))
        page.layout = self._layout_games

    def _layout_games(self, page, width):
        c = page.canvas
        c.delete("layout")
        self.card_items = {}
        y = self._text(c, self.px(2), 0, width, "Choose a game", "heading", TEXT) + self.px(12)
        for game in games.listed(self.shared):
            y = self._game_card(c, y, width, game)
        return y

    def _game_card(self, c, y, width, game):
        """Art, name, state and the mod's badge; a click opens the game's page."""
        px, pad = self.px, self.px(14)
        found = self._holds(self.folders.get(game.key, ""), game)
        installed, current = self.install_info.get(game.key, (False, True))
        tag = f"card:{game.key}"
        tags = ("layout", tag)
        art_size = (px(150), px(72))
        art_x, art_y = pad, y + pad
        c.create_image(art_x, art_y, anchor="nw", image=self.box(art_size, px(8), FIELD, FIELD, CARD), tags=tags)
        logo = self._logo(game, art_size[0] - px(16), art_size[1] - px(12))
        center = (art_x + art_size[0] // 2, art_y + art_size[1] // 2)
        if logo:
            c.create_image(*center, image=logo, tags=tags)
        else:
            c.create_text(*center, text=game.name, width=art_size[0] - px(16), justify="center",
                          font=self.fonts["card"], fill=TEXT, tags=tags)
        middle = art_y + art_size[1] // 2
        right = width - pad - px(6)
        c.create_text(right, middle, text="›", anchor="e", font=self.fonts["chevron"], fill=MUTED, tags=tags)
        right -= px(30)
        # One package installs every game, so its version shows once, in the picker's header.
        badge = "Installed" if installed else "Not installed" if found else ""
        if badge:
            fill, outline, color = (TINT, "#27557c", BLUE) if installed else (CARD, EDGE, MUTED)
            text = ("✓  " if installed else "") + badge
            size = (self.fonts["badge"].measure(text) + px(26), px(30))
            x = right - size[0]
            c.create_image(x, middle - size[1] // 2, anchor="nw", tags=tags,
                           image=self.box(size, px(8), fill, outline, CARD))
            c.create_text(x + size[0] // 2, middle, text=text, font=self.fonts["badge"], fill=color, tags=tags)
            right = x - px(14)
        text_x = art_x + art_size[0] + px(16)
        title = c.create_text(text_x, art_y + px(8), text=game.name, anchor="nw", font=self.fonts["card"], fill=TEXT,
                              tags=tags)
        line = c.bbox(title)[3] + px(3)
        if found and self.update_release:
            new = c.create_text(text_x, line, text="New:", anchor="nw", font=self.fonts["badge"], fill=ORANGE,
                                tags=tags)
            c.create_text(c.bbox(new)[2] + px(5), line, text=f"Update {self.update_release['version']}", anchor="nw",
                          font=self.fonts["detail"], fill=MUTED, tags=tags)
        else:
            status, color = ("Not found on this PC", MUTED) if not found else \
                ("Play in VR updates the mod files", ORANGE) if installed and not current else (game.blurb, MUTED)
            self._text(c, text_x, line, right, status, "detail", color, (tag,))
        bottom = art_y + art_size[1] + pad
        self.card_items[game.key] = (self._card(c, y, bottom, width, LINE, (tag,)), (width, bottom - y))
        return bottom + px(10)

    def _hover_card(self, game, hover):
        item, size = self.card_items.get(game.key, (None, None))
        if item is None:
            return
        page = self.pages["Games"]
        page.canvas.itemconfigure(item, image=self.box(size, self.px(10), CARD, "#4b5565" if hover else LINE))
        page.canvas.configure(cursor="hand2" if hover else "")

    def _card_clicked(self, game):
        self.show_game(game)

    def _logo(self, game, width, height):
        """Steam's library logo; for a game Steam has none for (Time Machine), its menu logo."""
        folder = self.folders.get(game.key, "")
        key = (game.key, folder, width, height)  # a folder found or located later gets its logo
        if key not in self.logos:
            logo = steam_logo(self.root, Path(self.steam_var.get().strip()), game.app_id, width, height)
            if logo is None and self._holds(folder, game):
                logo = menu_logo(self.root, Path(folder), game, width, height)
            self.logos[key] = logo
        return self.logos[key]

    # ----- Setup page -----------------------------------------------------------------------

    def _build_setup(self, page):
        c = page.canvas
        self.update_link = CanvasButton(self, c, "Update  ›", self.install_update, "link_accent", "#2a2116")
        self.open_button = CanvasButton(self, c, "Open", self.open_game, surface=CARD)
        self.change_button = CanvasButton(self, c, "Change", lambda: self.browse_game(self.selected), surface=CARD)
        # A game that is not installed offers where to get it.
        self.missing_buttons = (
            CanvasButton(self, c, "Get it on Steam", lambda: self.open_store(self.selected), surface=CARD),
            CanvasButton(self, c, "Locate folder", lambda: self.browse_game(self.selected), surface=CARD))
        self.steam_actions = (CanvasButton(self, c, "Change", self.browse_steam, surface=CARD),)
        self.install_button = CanvasButton(self, c, "Install mod", self.apply, surface=CARD)
        self.restore_button = CanvasButton(self, c, "Restore original files", self.restore, "link", CARD)
        page.layout = self._layout_setup

    def _layout_setup(self, page, width):
        c, px, game = page.canvas, self.px, self.selected
        c.delete("layout")
        y = self._update_banner(c, 0, width) if self.update_release else 0
        folder = self.folders.get(game.key, "")
        found = self._holds(folder, game)
        if found:
            y = self._setup_card(c, y, width, "ok", game.name, str(Path(folder)), (self.open_button, self.change_button),
                                 path=True)
        else:
            y = self._setup_card(c, y, width, "warn", f"Find {game.name}",
                                 "Not found on this PC. Install it from Steam, or locate its folder.",
                                 self.missing_buttons)
        steam_found = self._paths_found()[1]
        y = self._setup_card(c, y, width, "ok" if steam_found else "warn", "Steam",
                             str(Path(self.steam_var.get())) if steam_found else
                             "Choose steam.exe from your Steam folder.", self.steam_actions, path=steam_found)
        installed, current = self.install_info.get(game.key, (False, True))
        if installed:
            self.install_button.text = "Apply settings"
            detail = "Installed.  " + ("Play in VR updates its files to this launcher's version." if not current
                                       else "Settings apply the next time you play.")
            return self._setup_card(c, y, width, "ok" if current else "warn", "Portal 2 VR Enriched", detail,
                                    (self.restore_button, self.install_button))
        self.install_button.text = "Install mod"
        if found:
            return self._setup_card(c, y, width, "idle", "Portal 2 VR Enriched",
                                    "Not installed yet. Play in VR installs it; the original files are backed up first.",
                                    (self.install_button,))
        return self._setup_card(c, y, width, "idle", "Portal 2 VR Enriched", "Installs once the game is found.")

    def _update_banner(self, c, y, width):
        """The newer release the update check found, as a strip above the setup steps."""
        px, pad = self.px, self.px(16)
        bottom = y + px(48)
        middle = (y + bottom) // 2
        new = c.create_text(pad, middle, text="New", anchor="w", font=self.fonts["badge"], fill=ORANGE, tags="layout")
        x = c.bbox(new)[2] + px(12)
        c.create_text(x, middle, anchor="w", font=self.fonts["card"], fill=TEXT, tags="layout",
                      text=f"Portal 2 VR Enriched {self.update_release['version']}")
        self.update_link.text = "Updating…" if self._updating else "Update  ›"
        self.update_link.draw(width - pad - self.update_link.width(), middle - self.update_link.height // 2)
        self._card(c, y, bottom, width, "#6b4a23", fill="#2a2116")
        return bottom + px(10)

    # ----- Settings page --------------------------------------------------------------------

    def _build_settings(self, page):
        c, page.rows = page.canvas, []
        for item in settings.SETTINGS:
            if item.fixed is not None:
                continue
            var = self.vars[item.key]
            if item.toggle or item.choices in (("false", "true"), ("0", "1")):
                control = Toggle(self, c, var, item.toggle or item.choices)
            else:
                if item.choices:
                    widget = self._choice(c, var, dict(zip(item.choices, item.labels or item.choices)))
                else:
                    widget = ttk.Entry(c, textvariable=var, style="Launcher.TEntry", font=self.fonts["entry"],
                                       justify="right")
                page.bind_wheel(widget)
                control = Field(self, c, widget)
            page.rows.append((item, control))
        page.layout = self._layout_settings

    def _choice(self, canvas, var, names):
        """Read-only combobox showing names for the stored values."""
        values = {name: value for value, name in names.items()}
        shown = tk.StringVar(canvas, names.get(var.get(), var.get()))
        widget = ttk.Combobox(canvas, textvariable=shown, values=list(names.values()), state="readonly",
                              style="Launcher.TCombobox", font=self.fonts["entry"])
        widget.shown = shown  # Tk forgets a variable once Python drops it.

        def select(_):
            var.set(values[shown.get()])
            widget.selection_clear()
        widget.bind("<<ComboboxSelected>>", select)
        var.trace_add("write", lambda *_: shown.set(names.get(var.get(), var.get())))
        return widget

    def _layout_settings(self, page, width):
        c, px = page.canvas, self.px
        c.delete("layout")
        values = {key: var.get() for key, var in self.vars.items()}
        advanced = self.advanced_var.get() == "1"
        pad, top, group = px(16), None, None
        right, text_right = width - pad, width - pad - min(px(190), width // 3) - px(20)
        note = settings.GAME_FIXED_NOTES.get(self.selected.key)
        y = self._text(c, px(2), 0, width, f"These settings are for {self.selected.name} only; each game keeps "
                       "its own." + (f" {note}" if note else ""), "help", MUTED) + px(12)
        for item, control in page.rows:
            if not settings.visible(item, values, advanced, self.selected.key):
                control.hide()
                continue
            if item.group != group:
                if top is not None:
                    self._card(c, top, y, width)
                    y += px(14)
                group = item.group
                y = self._text(c, px(2), y, width, group, "group", BLUE) + px(6)
                top, y, first = y, y + px(14), True
            if not first:
                c.create_line(pad, y, right, y, fill=LINE, tags="layout")
                y += px(13)
            first, row = False, y
            c.dtag("row")
            bottom = self._text(c, pad, y, text_right, item.label, "row", TEXT)
            help_text = item.help
            if item.bounds:
                low, high = item.bounds
                help_text = f"{low:g} to {high:g}. " + help_text
            if help_text:
                bottom = self._text(c, pad, bottom + px(2), text_right, help_text.strip(), "help", MUTED)
            height = control.height if isinstance(control, Toggle) else px(32)
            if bottom - row < height:
                c.move("row", 0, (height - (bottom - row)) // 2)
                bottom = row + height
            if isinstance(control, Toggle):
                control.draw(right - control.width, (row + bottom - height) // 2)
            else:
                field_width = min(px(190), width // 3) if item.choices else px(110)
                control.draw(right - field_width, (row + bottom - height) // 2, field_width, height)
            y = bottom + px(13)
        if top is not None:
            self._card(c, top, y, width)
        if not advanced:
            y = self._text(c, px(2), y + px(12), width,
                           "Gun position, caption placement and more are under Advanced settings below.",
                           "help", MUTED)
        return y + px(6)

    # ----- Help page ------------------------------------------------------------------------

    def _build_help(self, page):
        c = page.canvas
        self.help_buttons = (
            CanvasButton(self, c, "Open mod log", self.open_log, surface=CARD),
            CanvasButton(self, c, "Open game folder", self.open_game, surface=CARD),
            CanvasButton(self, c, "Open backups", self.open_backups, surface=CARD),
            CanvasButton(self, c, "Preview config", self.show_preview, surface=CARD))
        self.link_buttons = (
            CanvasButton(self, c, "Guide and downloads", lambda: self.open_url(PROJECT_URL), "link", CARD),
            CanvasButton(self, c, "Report a problem", lambda: self.open_url(PROJECT_URL + "/issues"), "link", CARD),
            CanvasButton(self, c, "Support the mod on Ko-fi", lambda: self.open_url(KOFI_URL), "link", CARD))
        page.layout = self._layout_help

    def _info_card(self, c, y, width, title, body, buttons=(), gap=8):
        px, pad = self.px, self.px(16)
        title_item = c.create_text(pad, y + px(14), text=title, anchor="nw", font=self.fonts["card"], fill=TEXT,
                                   tags="layout")
        bottom = c.bbox(title_item)[3]
        if body:
            bottom = self._text(c, pad, bottom + px(4), width - pad, body, "detail", MUTED)
        x, row = pad, bottom + px(12)
        for button in buttons:
            if x + button.width() > width - pad:
                x, row = pad, row + button.height + px(8)
            button.draw(x, row)
            x += button.width() + px(gap)
            bottom = row + button.height
        bottom += px(16)
        self._card(c, y, bottom, width)
        return bottom + px(12)

    def _layout_help(self, page, width):
        c = page.canvas
        c.delete("layout")
        y = self._info_card(c, 0, width, "Something went wrong?",
                            f"The mod log says what happened in {self.selected.name}; attach it to a bug report. "
                            "Detailed log under Advanced settings adds more to it.", self.help_buttons)
        y = self._info_card(c, y, width, "Links", "", self.link_buttons, gap=28)
        return self._info_card(
            c, y, width, "About",
            "Unofficial fan project, not affiliated with Valve. Built on Gistix/portal2vr and "
            "mmadej20/portal2vr-ultimate. Needs a supported game for Windows, Steam and SteamVR.\n\n"
            "Play in VR installs the mod with this game's settings and starts it. Settings save as you change "
            "them, separately for each game, and apply the next time you play. Your original game files are "
            "backed up before the first install; Restore original files on the Setup tab puts them back. Keep "
            "the launcher's tools folder: it holds those backups and your settings.")

    # ----- Settings state -------------------------------------------------------------------

    def _snapshot(self):
        """The preferences file and the game settings file as a save writes them now.

        The open game's values come from its rows; a ValueError names the setting that is not valid.
        """
        selected = settings.validate_settings(settings.user_values(
            {key: var.get() for key, var in self.vars.items()}))
        values = {key: selected if key == self.selected.key else settings.validate_settings(settings.user_values(v))
                  for key, v in self.game_values.items()}
        prefs = {"version": 1, "game_dir": self.game_var.get().strip(), "steam_exe": self.steam_var.get().strip(),
                 "values": values[self.shared.key]}
        folders = {key: path for key, path in self.folders.items() if path}
        if folders:
            prefs["game_dirs"] = folders
        taken = {key: dict(values) for key, values in self.taken.items() if values}
        if taken:
            prefs["ingame_taken"] = taken
        return prefs, {"version": 1, "game": self.shared.key, "game_dir": prefs["game_dir"], "values": values}

    def preferences(self):
        """The shared preferences file: the values of the game in game_dir, readable by older launchers."""
        return self._snapshot()[0]

    def _write(self, prefs, game_prefs):
        # The preferences file goes first: should the second write fail, its values still win
        # for their game at the next start (settings.load_game_settings).
        settings.save_preferences(self.preferences_path, prefs)
        settings.save_game_settings(self.game_settings_path, game_prefs["game"], game_prefs["game_dir"],
                                    game_prefs["values"])
        self.saved = (prefs, game_prefs)

    def _friendly(self, error):
        """A validation error in the words the Settings page uses."""
        text = str(error)
        key, sep, rest = text.partition(": ")
        item = settings.BY_KEY.get(key)
        return f"{item.label}: {rest}" if sep and item else text

    def _show_values(self):
        """Fill the rows with the open game's values, as nobody's change."""
        quiet, self._quiet = self._quiet, True
        try:
            for key, value in self.game_values[self.selected.key].items():
                if key in self.vars:
                    self.vars[key].set(value)
        finally:
            self._quiet = quiet
        self.invalid = False
        self.pages["Settings"].relayout()

    def _setting_changed(self, key):
        if self._quiet:
            return
        self._announce = True
        values = {name: var.get() for name, var in self.vars.items()}
        linked = settings.coupled_changes(values, key)
        for name, value in linked.items():
            self.vars[name].set(value)
        self.game_values[self.selected.key] = {name: var.get() for name, var in self.vars.items()}
        if key in LAYOUT_KEYS or linked:
            self.pages["Settings"].relayout()
        self._changed()

    def _changed(self, *_):
        try:
            snapshot = self._snapshot()
            self.invalid = False
        except ValueError as error:
            # An earlier change waiting to be saved waits for this value to be fixed.
            self._cancel_save()
            self.invalid = True
            self._next_error = True
            self.status_var.set(self._friendly(error))
        else:
            if not self._quiet and snapshot != self.saved:
                self._schedule_save()
        self._paint_header()

    def _settle(self):
        """Before the open game changes, values left invalid there go back to the saved ones, so
        the other changes made on its page can still be saved."""
        if not self.invalid:
            return
        game = self.selected
        saved = self.saved[1]["values"].get(game.key) or settings.recommended_settings()
        values, names = {key: var.get() for key, var in self.vars.items()}, []
        for _ in range(len(values)):
            try:
                settings.validate_settings(settings.user_values(values))
                break
            except ValueError as error:
                key = str(error).partition(":")[0]
                if key in saved and values.get(key) != saved[key]:
                    values[key] = saved[key]
                    names.append(settings.BY_KEY[key].label)
                else:
                    values, names = dict(saved), []
                    break
        self.game_values[game.key] = values
        self._show_values()
        self._changed()
        self._announce = False  # The message below says what happened; the save stays quiet.
        self._next_error = True
        self.status_var.set(f"{' and '.join(names) or 'Every setting'} in {game.name} went back to the saved "
                            "value: the value entered was not valid.")

    def _cancel_save(self):
        if self._save_job:
            self.root.after_cancel(self._save_job)
            self._save_job = None

    def _schedule_save(self):
        self._cancel_save()
        self._save_job = self.root.after(SAVE_DELAY_MS, self._autosave)

    def _autosave(self):
        # Only a setting the user changed says so; a game switch keeps its own message.
        announce, self._announce, self._save_job = self._announce, False, None
        self.save(announce=announce)

    def _error(self, error):
        self._next_error = True
        self.status_var.set(str(error))
        messagebox.showerror("Portal 2 VR Enriched", str(error), parent=self.root)

    def save(self, announce=True):
        """Write the settings to the launcher's own files now; game files do not change."""
        self._cancel_save()
        self._announce = False
        try:
            self._write(*self._snapshot())
            if announce:
                self.status_var.set(f"Settings saved for {self.selected.name}. They apply the next time you play it.")
            return True
        except (OSError, ValueError, RuntimeError) as error:
            self._error(error)
            return False

    def reset_recommended(self):
        game = self.selected
        if not messagebox.askyesno("Restore recommended settings",
                                   f"Set every {game.name} setting back to the recommended value?\n\n"
                                   "Other games keep their own settings, and the folders stay as they are.",
                                   parent=self.root):
            return
        self.game_values[game.key] = settings.recommended_settings()
        self._show_values()
        self.save(announce=False)
        self._changed()
        self.status_var.set(f"Recommended settings restored for {game.name} and saved.")

    def copy_to_all_games(self):
        """Give every other game the open game's settings, after asking."""
        game = self.selected
        try:
            values = self._snapshot()[1]["values"][game.key]
        except ValueError as error:
            self._error(f"{self._friendly(error)}. Fix it before copying the settings.")
            return
        names = [other.name for other in games.listed(self.shared) if other != game]
        listed = ", ".join(names[:-1]) + " and " + names[-1] if len(names) > 1 else "".join(names)
        if not messagebox.askyesno("Copy to all games",
                                   f"Give {listed} the same settings as {game.name}?\n\nTheir own settings are "
                                   "replaced, anti-aliasing and gun position included. Each game gets them the next "
                                   "time you play it.", parent=self.root):
            return
        for key in self.game_values:
            if key != game.key:
                self.game_values[key] = dict(values)
        if self.save(announce=False):
            self.status_var.set(f"{game.name}'s settings copied to {listed} and saved.")

    def _import_ingame(self, game):
        """Take the Options > VR changes made in a game since the launcher last looked; returns how
        many settings changed.

        The game keeps its file until the next install, so values already taken are remembered:
        a later change here must not be undone by the same old file at the next start.
        """
        folder = self.folders.get(game.key, "")
        if game == self.selected and self.invalid:
            return 0  # Its values are being typed; the next look takes the file.
        found = settings.read_ingame_settings(Path(folder)) if self._holds(folder, game) else {}
        self.ingame[game.key] = found
        before = self.taken.get(game.key, {})
        fresh = {key: value for key, value in found.items() if before.get(key) != value}
        current = self.game_values[game.key]
        merged = settings.merge_ingame_settings(current, fresh)
        changed = [key for key in merged if merged[key] != current[key]]
        if changed:
            self.game_values[game.key] = merged
            if game == self.selected:
                self._show_values()
        if found:
            self.taken[game.key] = dict(found)
        else:
            self.taken.pop(game.key, None)
        return len(changed)

    def _import_all(self):
        """Take every found game's Options > VR changes; True when the settings or that record changed."""
        before, notes = {key: dict(values) for key, values in self.taken.items()}, []
        for game in games.KNOWN:
            count = self._import_ingame(game)
            if count:
                notes.append((count, game.name))
        if len(notes) == 1:
            count, name = notes[0]
            self.status_var.set(f"Took {count} setting{'s' if count > 1 else ''} you changed in {name} "
                                "under Options > VR.")
        elif notes:
            self.status_var.set("Took the settings you changed under Options > VR: " +
                                ", ".join(f"{count} in {name}" for count, name in notes) + ".")
        return bool(notes) or self.taken != before

    def config_preview(self):
        template = (self.repo / "L4D2VR/config.txt").read_text(encoding="utf-8")
        return core.apply_config_values(template, self._snapshot()[1]["values"][self.selected.key])

    def show_preview(self):
        try:
            text = self.config_preview()
        except (OSError, ValueError) as error:
            self._error(error)
            return
        window = tk.Toplevel(self.root, bg=BG)
        window.title(f"{self.selected.name} config preview — not applied")
        window.geometry(f"{self.px(930)}x{self.px(640)}")
        dark_title_bar(window)
        view = tk.Text(window, bg=FIELD, fg=TEXT, insertbackground=TEXT, selectbackground="#24557d",
                       font=("Consolas", 10), wrap="none", padx=12, pady=12, bd=0, highlightthickness=0)
        scroll = ttk.Scrollbar(window, command=view.yview, style="Launcher.Vertical.TScrollbar")
        scroll.pack(side="right", fill="y")
        view.configure(yscrollcommand=scroll.set)
        view.pack(fill="both", expand=True)
        view.insert("1.0", text)
        view.configure(state="disabled")

    # ----- Games and install ----------------------------------------------------------------

    @staticmethod
    def _holds(folder, game):
        """True when the folder is an install of this game."""
        return bool(folder and folder.strip()) and (Path(folder) / "portal2.exe").is_file() and \
            games.detect(Path(folder)) == game

    def _lookup(self, game):
        steam = Path(self.steam_var.get().strip())
        try:
            found = find_game(steam.parent, game) if steam.is_file() else None
        except (OSError, ValueError):
            found = None
        return str(found) if found else ""

    def _find_folders(self, prefs):
        """Each game's folder: the selected one, one chosen earlier, or the one Steam knows."""
        current, saved = games.detect(Path(prefs["game_dir"])), prefs.get("game_dirs", {})
        steam = Path(prefs["steam_exe"])
        folders = {}
        for game in games.listed(current):
            folder = prefs["game_dir"] if game == current else saved.get(game.key, "")
            if game != current and not self._holds(folder, game):
                try:
                    found = find_game(steam.parent, game) if steam.is_file() else None
                except (OSError, ValueError):
                    found = None
                folder = str(found) if found else ""
            folders[game.key] = folder
        return folders

    def _paths_found(self):
        steam = Path(self.steam_var.get())
        return (self._holds(self.folders.get(self.selected.key, ""), self.selected),
                steam.is_file() and steam.name.lower() == "steam.exe")

    def _game(self):
        return self.selected

    def _state_path(self, game=None):
        """Each game keeps its own install record and backups."""
        return games.state_path(self.install_state_path, game or self.selected)

    def _read_sources(self):
        """The mod files this launcher installs, by target: digests, and the SteamVR manifest that
        each game gets its own copy of. Its settings file is left out: it changes with them."""
        sources = {}
        for source, target in core.SOURCE_TO_TARGET:
            if target == "VR/config.txt":
                continue
            try:
                payload = (self.repo / source).read_bytes()
            except OSError:
                continue
            sources[target] = payload if target == "VR/manifest.vrmanifest" else hashlib.sha256(payload).hexdigest()
        return sources

    def _read_install(self, game):
        """(installed, current): whether the game has the mod, and whether its files are still the
        ones this launcher installs (not after an update, until Play in VR installs it again)."""
        try:
            managed = core.load_state(self._state_path(game))["managed_files"]
        except (OSError, ValueError, RuntimeError):
            return False, True
        if not managed:
            return False, True
        if self._sources is None:
            self._sources = self._read_sources()
        for target, source in self._sources.items():
            if isinstance(source, bytes):
                try:
                    source = hashlib.sha256(core.manifest_for_game(source, game)).hexdigest()
                except ValueError:
                    continue
            if target in managed and managed[target] != source:
                return True, False
        return True, True

    def _read_installs(self):
        self._sources = None  # The launcher's own files are read again, once.
        return {game.key: self._read_install(game) for game in games.KNOWN}

    def _read_installed(self, game=None):
        return self._read_install(game or self.selected)[0]

    def _game_changed(self, *_):
        """The selected folder changed: a game's page opened, a folder was chosen, or a test set it."""
        folder = self.game_var.get().strip()
        game = games.detect(Path(folder))
        if folder:
            self.folders[game.key] = folder
        self.shared = game
        self._select(game)

    def _select(self, game):
        """Make a game the one the pages show and Play in VR starts."""
        if game != self.selected:
            self._settle()
            if self._save_job:
                # A change still waiting is saved, and announced, under its own game; save() cancels the wait.
                self.save(announce=self._announce)
            self._announce = False
            self.selected = game
            self._show_values()
        folder = self.folders.get(game.key, "")
        if self._holds(folder, game) and folder != self.game_var.get().strip():
            self.game_var.set(folder)  # Its trace comes back here for the same game.
            return
        if not self._quiet:
            count = self._import_ingame(game)
            if count:
                self.import_note = (f"Took {count} setting{'s' if count > 1 else ''} you changed in "
                                    f"{game.name} under Options > VR.")
        self._refresh_install()
        self._draw_game_header()
        self.pages["Help"].relayout()
        self._changed()

    def _steam_changed(self, *_):
        self.logos.clear()
        for game in games.GAMES:
            if not self._holds(self.folders.get(game.key, ""), game):
                self.folders[game.key] = self._lookup(game) or self.folders.get(game.key, "")
        self._changed()
        self._draw_game_header()
        for name in ("Games", "Setup"):
            self.pages[name].relayout()

    def _refresh_install(self):
        self.install_info = self._read_installs()
        self.installed = self.install_info[self.selected.key][0]
        for button in (self.restore_button, self.install_button):
            button._set("normal")  # The action may move or remove it from under the pointer.
        self._paint_header()
        for name in ("Games", "Setup"):
            self.pages[name].relayout()

    def browse_game(self, game=None):
        game = game or self.selected
        path = filedialog.askdirectory(parent=self.root, title=f"Select the {game.name} folder (it holds portal2.exe)",
                                       initialdir=self.folders.get(game.key) or self.game_var.get())
        if not path:
            return
        folder = Path(path)
        if not (folder / "portal2.exe").is_file():
            self._error(FileNotFoundError(f"portal2.exe is not in {folder}. Choose the folder of {game.name}."))
            return
        self.import_note = ""
        chosen = games.detect(folder)
        self.folders[chosen.key] = str(folder)
        self.game_var.set(str(folder))
        lead = f"That folder holds {chosen.name}, which is now open." if chosen != game else \
            f"{game.name} folder set."
        self.status_var.set(" ".join(filter(None, (lead, self.import_note))))

    def browse_steam(self):
        path = filedialog.askopenfilename(parent=self.root, title="Select Steam.exe",
                                         initialdir=str(Path(self.steam_var.get()).parent),
                                         filetypes=[("Steam executable", "steam.exe")])
        if path:
            self.steam_var.set(path)

    def _prepare(self, launch=False):
        game = self.selected
        if game_is_running():
            raise RuntimeError(f"Close {game.name} before changing game files or launching again.")
        prefs, game_prefs = self._snapshot()
        folder = self.folders.get(game.key, "")
        if not self._holds(folder, game):
            raise FileNotFoundError(f"{game.name} was not found on this PC: choose its folder on the Setup tab.")
        game_dir, steam = Path(folder), Path(prefs["steam_exe"])
        if launch:
            core.validate_launch_paths(self.repo, game_dir, steam)
        core.plan_install(self.repo, game_dir, "baseline", config_values=game_prefs["values"][game.key])
        core.recover_pending_transaction(self._state_path())
        state = core.load_state(self._state_path())
        if not state["managed_files"] and not messagebox.askyesno(
                "Install Portal 2 VR Enriched", f"Install the mod in:\n{game_dir}\n\n"
                "Existing files will be backed up first. You can restore them from the Setup tab.",
                parent=self.root):
            return None
        return prefs, game_prefs

    def _stage(self, snapshot):
        self._write(*snapshot)
        game = self.selected
        folder = Path(self.folders[game.key])
        core.stage_install(self.repo, folder, self._state_path(), "baseline",
                           config_values=snapshot[1]["values"][game.key])
        # config.txt now carries the imported in-game values; an unretired file would
        # override later launcher edits.
        if settings.retire_ingame_settings(folder, self.ingame.get(game.key, {})):
            self.taken.pop(game.key, None)
            self._write(*self._snapshot())
        self.ingame[game.key] = {}
        self.gun_note = self._sync_full_gun(folder, game)
        self._refresh_install()
        self._changed()

    @staticmethod
    def _sync_full_gun(folder, game):
        """Every game whose gun the launcher knows gets the full gun. When it cannot be built the
        game still starts, with its own gun, and the status line says why."""
        try:
            return full_gun_install.sync(folder, game, True)
        except (OSError, ValueError, RuntimeError) as error:
            return f"The full 3D portal gun was not installed: {error}"

    def apply(self):
        """Install the mod with the open game's settings without starting it."""
        try:
            snapshot = self._prepare()
            if snapshot is None:
                return
            self._stage(snapshot)
            self.status_var.set(" ".join(filter(None, (
                f"Mod and settings installed in {self.selected.name}. Your original files stay backed up.",
                self.gun_note))))
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            self._error(self._friendly(error) if isinstance(error, ValueError) else error)
        except Exception as error:  # noqa: BLE001 - see _unexpected
            self._unexpected(error)

    def _unexpected(self, error):
        """A fault nobody planned for. The packaged launcher has no console, so an exception
        that escaped a button would vanish and the button would seem to do nothing."""
        self._error(f"Unexpected error ({type(error).__name__}): {error}. "
                    "Please report it on GitHub with this message.")

    def launch(self):
        staged = False
        try:
            snapshot = self._prepare(launch=True)
            if snapshot is None:
                return
            self._stage(snapshot)
            staged = True
            steam = Path(snapshot[0]["steam_exe"])
            game = self.selected
            subprocess.Popen(core.build_steam_command(steam, game.app_id), cwd=str(steam.parent))
            self.status_var.set(" ".join(filter(None, (
                f"{game.name} is starting through Steam; SteamVR opens with it.", self.gun_note))))
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            if staged:
                error = RuntimeError(f"Steam launch failed: {error}. Mod files and backups are retained; "
                                     "retry or use Restore original files.")
            self._error(self._friendly(error) if isinstance(error, ValueError) else error)
        except Exception as error:  # noqa: BLE001 - see _unexpected
            self._unexpected(error)

    def restore(self):
        try:
            if game_is_running():
                raise RuntimeError(f"Close {self.selected.name} before restoring game files.")
            state_path = self._state_path()
            recovered = core.recover_pending_transaction(state_path)
            state = core.load_state(state_path)
            if not state["managed_files"]:
                core.restore_install(Path(state["game_dir"]), state_path)
                self.status_var.set("Interrupted operation recovered; original files restored." if recovered else
                                    "No files are currently managed by the launcher.")
                return
            game = Path(state["installed_game_dir"])
            if not messagebox.askyesno("Restore original files", f"Remove the mod and restore the original files in:"
                                       f"\n{game}\n\nYour settings and the backup are kept.", parent=self.root):
                return
            core.restore_install(game, state_path)
            gun = ""
            try:
                if full_gun_install.remove(game, games.detect(game)):
                    gun = " The full 3D portal gun was removed."
            except (OSError, ValueError, RuntimeError) as error:
                gun = f" The full 3D portal gun could not be removed: {error}"
            self.status_var.set("Original files restored. Your settings and the backup are kept." + gun)
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            self._error(error)
        except Exception as error:  # noqa: BLE001 - see _unexpected
            self._unexpected(error)
        finally:
            self._refresh_install()

    # ----- Opening things -------------------------------------------------------------------

    def _open(self, path):
        try:
            if not path.exists():
                raise FileNotFoundError(f"Not found: {path}")
            os.startfile(str(path))
        except (OSError, ValueError) as error:
            self._error(error)

    def _folder(self):
        return Path(self.folders.get(self.selected.key) or self.game_var.get())

    def open_game(self):
        self._open(self._folder())

    def open_log(self):
        self._open(self._folder() / "bin/portal2vr.log")

    def open_backups(self):
        self._open(self._state_path().parent / ".launcher-backups")

    def open_store(self, game):
        try:
            os.startfile(f"steam://store/{game.app_id}")
        except OSError:
            self.open_url(f"https://store.steampowered.com/app/{game.app_id}/")

    def open_url(self, url):
        webbrowser.open(url)

    # ----- Updates --------------------------------------------------------------------------

    def _background(self, work, done):
        """Run work on a thread; done(result, error) runs on the window's thread afterwards."""
        outcome = {}

        def run():
            try:
                outcome["result"] = work()
            except update.UpdateError as error:
                outcome["error"] = error
            except Exception as error:  # noqa: BLE001 - reported, never raised on the thread
                outcome["error"] = update.UpdateError(f"{type(error).__name__}: {error}")

        thread = threading.Thread(target=run, daemon=True)
        thread.start()

        def poll():
            if thread.is_alive():
                self.root.after(150, poll)
            else:
                done(outcome.get("result"), outcome.get("error"))
        self.root.after(150, poll)

    def _start_update_check(self):
        """A release package asks GitHub for a newer release; a source checkout never does."""
        if not self.version:
            return
        update.remove_leftovers(self.repo)
        self._background(update.latest_release, self._update_checked)

    def _update_checked(self, release, error):
        # No network or no newer release: the launcher just carries on.
        if error or not release or not update.is_newer(release["version"], self.version):
            return
        self.update_release = release
        self.update_button = CanvasButton(self, self.canvas, f"Update to {release['version']}",
                                          self.install_update, "link_accent")
        self._draw_update()
        for name in ("Games", "Setup"):
            self.pages[name].relayout()
        if not self.status_error:
            self.status_var.set(f"Portal 2 VR Enriched {release['version']} is available; "
                                "Update installs it and restarts the launcher.")

    def _draw_update(self):
        button = self.update_button
        if not button or not self.size:
            return
        x = self.size[0] - 2 * self.close_button.width() - self.px(12) - button.width()
        button.draw(x, self.px(4))

    def install_update(self):
        release = self.update_release
        if not release or self._updating:
            return
        version = release["version"]
        if not messagebox.askyesno(
                "Update Portal 2 VR Enriched",
                f"Download and install {version}?\n\nThe settings of every game are kept. The launcher restarts "
                "when it is done, and each game gets the new mod files the next time you press Play in VR.",
                parent=self.root):
            return
        self._updating = True
        self.update_button.text = f"Updating to {version}…"
        self._draw_update()
        self.pages["Setup"].relayout()
        self.status_var.set(f"Downloading and checking {version}…")

        def work():
            update.install_update(update.download_update(release), self.repo)

        self._background(work, lambda _, error: self._update_installed(version, error))

    def _update_installed(self, version, error):
        if error:
            self._updating = False
            self.update_button.text = f"Update to {version}"
            self._draw_update()
            self.pages["Setup"].relayout()
            self._error(f"{error}\n\nNothing was changed; you can try again or download the release from GitHub.")
            return
        self.update_release = None
        self.update_button.text = f"Updated to {version}"
        self._draw_update()
        for name in ("Games", "Setup"):
            self.pages[name].relayout()
        self.status_var.set(f"{version} installed. Restarting the launcher…")
        self.root.after(400, self._restart)

    def _restart(self):
        if not getattr(sys, "frozen", False) or not self.close():
            return
        # A fresh copy of the new executable, not a child that reuses this one's unpacked files.
        environment = dict(os.environ, PYINSTALLER_RESET_ENVIRONMENT="1")
        subprocess.Popen([sys.executable], cwd=str(self.repo), env=environment)

    def close(self):
        if self.invalid:
            if not messagebox.askyesno("Setting not saved", "One setting has a value that is not valid, so it was "
                                       "not saved. Close anyway?", parent=self.root):
                return False
        elif self._save_job or self._snapshot() != self.saved:
            if not self.save(announce=False):
                return False
        self.root.destroy()
        return True


def package_self_test(report: Path) -> int:
    """Exercise the actual packaged UI/installer using temporary game fixtures."""
    import json
    from tempfile import TemporaryDirectory
    result = {"frozen": bool(getattr(sys, "frozen", False)), "package_root": str(REPO)}
    root = None
    try:
        with TemporaryDirectory(prefix="portal2vr-package-test-") as temporary:
            folder = Path(temporary)
            game, steam = folder / "Portal 2", folder / "steam.exe"
            (game / "bin").mkdir(parents=True)
            (game / "portal2.exe").write_bytes(b"fixture")
            steam.write_bytes(b"fixture")
            original = game / "bin/d3d9.dll"
            original.write_bytes(b"fixture original")
            state = folder / "state.json"
            root = tk.Tk()
            root.withdraw()
            app = Launcher(root, REPO, folder / "preferences.json", state)
            borderless_window(root)
            values = settings.recommended_settings()
            app.game_var.set(str(game))
            app.steam_var.set(str(steam))
            app.show_game(games.PORTAL2)
            app.config_preview()
            app.show_games()
            root.update_idletasks()
            planned = core.plan_install(REPO, game, "baseline", config_values=values)
            core.stage_install(REPO, game, state, "baseline", config_values=values)
            core.restore_install(game, state)
            if original.read_bytes() != b"fixture original" or (game / "VR").exists():
                raise RuntimeError("Packaged installer failed fixture restoration")
            result.update(ok=True, payload_count=len(planned), tkinter=True, restored=True)
    except Exception as error:
        result.update(ok=False, error=str(error))
    finally:
        if root:
            root.destroy()
        report.parent.mkdir(parents=True, exist_ok=True)
        report.write_text(json.dumps(result, indent=2), encoding="utf-8")
    return 0 if result["ok"] else 1


def main():
    prepare_frozen_process()
    if len(sys.argv) == 3 and sys.argv[1] == "--self-test":
        return package_self_test(Path(sys.argv[2]))
    if sys.platform == "win32":
        # Crisp text and artwork on scaled displays; Launcher.px follows the system DPI.
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
            # Its own taskbar identity; under pythonw the button would show Python's icon.
            ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID(art.APP_ID)
        except (AttributeError, OSError):
            pass
    root = tk.Tk()
    root.withdraw()
    try:
        Launcher(root, find_paths=find_installation, check_updates=True)
        borderless_window(root)
    except (OSError, ValueError, RuntimeError) as error:
        messagebox.showerror("Portal 2 VR Enriched startup", f"{error}\n\nNo game files were changed. "
                             "Keep the state and backup files; do not delete them to repair an installation.", parent=root)
        root.destroy()
        return 1
    root.deiconify()
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
