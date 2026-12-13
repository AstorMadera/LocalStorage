/*
 * LocalStorage - project folders backup to an external drive
 * File:    theme.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.3   Modified: 13.12.2026
 */
#pragma once

#include <QColor>
#include <QIcon>
#include <QPalette>
#include <QString>

class QApplication;

// Colours, app icon and style sheet: the classic look (light or dark) or the modern one.
//
// Two choices, both made ONCE, in apply(), which main() calls before any widget is built:
//  - the look (AppOptions::look, «Вигляд» in the settings, passed in by requestLook()):
//      classic        - the look the app always had: the light look (platform style, no
//                       palette of ours) or, when the system is in dark mode, the classic dark
//                       scheme (Fusion + dark palette); i.e. exactly the behaviour of 1.2;
//      modern-light   - the modern look (Fluent-like: Fusion + proxy style + palette + sheet),
//      modern-dark      light, dark, or following the system's light/dark mode;
//      modern-system
//  - the scheme (light or dark) within it, from:
//   1. environment variable LOCALSTORAGE_THEME (testing override; wins over everything):
//        light | dark | system | classic  - the classic look, light / dark / by the system
//        modern-light | modern-dark       - the modern look, light / dark
//        modern | modern-system           - the modern look by the system
//   2. requestLook() / request(), if called before apply(), else
//   3. the system: QStyleHints::colorScheme(), falling back to the registry value
//      HKCU\...\Themes\Personalize\AppsUseLightTheme.
// The app stays in that look until it is restarted: after Windows is switched between light
// and dark, or the setting is changed, a restart is needed (widgets copy the colours below
// when they are built).
namespace theme {
enum class Scheme { Light, Dark };
enum class Preference { System, Light, Dark };
// The «Вигляд» setting.
enum class Look { Classic, ModernLight, ModernDark, ModernSystem };

// Semantic colours of one scheme.
struct Colors
{
    QColor accent;
    QColor accentHover;
    QColor ok;
    QColor warn;
    QColor error;
    QColor muted;
    QColor other;   // data of another computer
};

// The light colours (the look the app always had). constexpr, so the storage below is
// constant-initialised: usable at any time, even before QApplication exists.
inline constexpr Colors kLight{
    QColor(0x3E, 0x5C, 0x76), QColor(0x34, 0x50, 0x6A), QColor(0x4E, 0x7D, 0x4E),
    QColor(0xA8, 0x79, 0x2F), QColor(0xA0, 0x49, 0x3F), QColor(0x7A, 0x80, 0x88),
    QColor(0x2E, 0x6F, 0xB5)};

namespace detail {
// The colours in use; light until apply() chooses the scheme. Write only through apply().
inline Colors current = kLight;
}

// Source compatible with the former `inline const QColor` constants: read-only references to
// the colours in use (constant-initialised, so there is no static-initialisation order issue).
// Read them when a widget is built or painted; a copy taken before apply() stays light.
inline const QColor &accent = detail::current.accent;
inline const QColor &accentHover = detail::current.accentHover;
inline const QColor &ok = detail::current.ok;
inline const QColor &warn = detail::current.warn;
inline const QColor &error = detail::current.error;
inline const QColor &muted = detail::current.muted;
inline const QColor &other = detail::current.other;

// Asks for a scheme of the classic look; takes effect only if called before apply().
// LOCALSTORAGE_THEME still wins.
void request(Preference p);
// Asks for a look (the setting); takes effect only if called before apply(). Classic keeps
// the scheme of request() (the system's by default). LOCALSTORAGE_THEME still wins.
void requestLook(Look l);
// The setting's stored values: classic, modern-light, modern-dark, modern-system.
QString lookKey(Look l);
Look lookFromKey(const QString &key);   // unknown or empty: Classic
// The scheme in use after apply(); before it, the scheme apply() would choose now.
Scheme scheme();
// Whether the modern look is in use (after apply()) or would be chosen now (before it).
bool modern();
// What the system says now (QStyleHints, else the registry; Light when unknown).
Scheme systemScheme();

// The classic colours of a scheme.
Colors colors(Scheme s);
// The full palette of the classic dark look (Fusion). The classic light look keeps the
// style's own palette.
QPalette darkPalette();

// The modern look: semantic tokens of one variant; palette, style sheet and the colours
// above all come from them (one definition for light and dark).
struct Tokens
{
    QColor window;           // layer 0: the window background
    QColor surface;          // layer 1: cards, lists, fields (QPalette::Base)
    QColor raised;           // layer 2: menus, tooltips, popups
    QColor alternate;        // alternating rows
    QColor text;
    QColor textMuted;        // secondary text, captions, hints
    QColor textDisabled;
    QColor border;           // hairline: cards, lists, separators
    QColor borderStrong;     // controls: buttons, fields
    QColor borderInput;      // the bottom line of fields, outlines of check boxes
    QColor control;          // buttons
    QColor controlHover;
    QColor controlPressed;
    QColor controlDisabled;
    QColor hover;            // rows, flat buttons (may be translucent)
    QColor pressed;          // (may be translucent)
    QColor track;            // progress bar and scroll bar tracks
    QColor scrollThumb;
    QColor accent;           // fill: primary button, check boxes, progress
    QColor accentHover;
    QColor accentPressed;
    QColor onAccent;         // text on accent
    QColor accentText;       // accent as text and lines: links, focus ring, selection bar
    QColor toggle;           // fill of checked check boxes and radio buttons, progress
    QColor toggleHover;
    QColor onToggle;         // the check mark on it
    QColor selection;        // selected row (tinted); text stays `text`
    QColor selectionInactive;
    Colors semantic;         // theme::accent, ok, warn, error, muted, other
};
Tokens modernTokens(Scheme s);
QPalette modernPalette(Scheme s);
// The style sheet of a look (exposed for the tests).
QString styleSheet(bool modern, Scheme s);

// Chooses look and scheme, sets style, palette and style sheet. Call once, after
// QApplication is constructed and before any widget is built.
// A future live switch would go here: connect QStyleHints::colorSchemeChanged, re-run the
// choice and emit a `theme::changed` signal for widgets to re-read the colours (today the
// colours are copied into items and style sheets, so that needs the other files to cooperate).
void apply(QApplication &app);
QIcon appIcon(bool busy = false);
QString colorCss(const QColor &c);
}
