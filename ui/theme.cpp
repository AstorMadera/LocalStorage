/*
 * LocalStorage - project folders backup to an external drive
 * File:    theme.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.3   Modified: 13.12.2026
 */
#include "theme.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QHash>
#include <QImage>
#include <QListView>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QProxyStyle>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QStyleFactory>
#include <QStyleHints>
#include <QStyleOption>
#include <QTableView>
#include <QTemporaryDir>
#include <QToolTip>
#include <QTreeView>

#include <cmath>
#include <optional>

namespace theme {
namespace {
// Copying kLight is a constant expression (this line fails to compile otherwise), so
// detail::current = kLight is constant-initialised, before any dynamic initialisation.
[[maybe_unused]] constexpr Colors kLightCopyProbe = kLight;

// The dark look. Text and semantic colours keep >= 4.5:1 against Window, Base,
// AlternateBase, Button and ToolTipBase (tests/tst_theme.cpp computes the ratios).
namespace dark {
constexpr QColor window(0x20, 0x23, 0x27);
// Fields and lists are a step LIGHTER than the window: Fusion outlines them with
// window.darker(140), which alone hardly shows on a dark window.
constexpr QColor base(0x2A, 0x2D, 0x32);
constexpr QColor alternateBase(0x2F, 0x32, 0x37);
constexpr QColor button(0x33, 0x37, 0x3D);
constexpr QColor text(0xE3, 0xE6, 0xEA);
constexpr QColor disabledText(0x80, 0x86, 0x8E);
constexpr QColor disabledBase(0x25, 0x28, 0x2C);
constexpr QColor disabledButton(0x2A, 0x2D, 0x31);
constexpr QColor light(0x56, 0x5C, 0x64);
constexpr QColor midlight(0x3A, 0x40, 0x48);   // progress bar track (progresspanel.cpp)
constexpr QColor mid(0x4A, 0x50, 0x58);        // frame line of the progress panel
constexpr QColor darkRole(0x14, 0x15, 0x18);
constexpr QColor shadow(0x0B, 0x0C, 0x0D);
constexpr QColor highlight(0x2F, 0x5F, 0x8A);
constexpr QColor link(0x7D, 0xB8, 0xF5);
constexpr QColor linkVisited(0xB9, 0xA0, 0xEA);
constexpr QColor tooltipBase(0x2B, 0x2F, 0x34);
constexpr QColor brightText(0xFF, 0x7A, 0x6B);
// The "primary" button: white text on a darker accent (the text accent is too light for it).
constexpr QColor primary(0x3A, 0x68, 0x90);
constexpr QColor primaryHover(0x44, 0x7A, 0xA6);
constexpr QColor primaryPressed(0x30, 0x57, 0x7A);
constexpr QColor primaryDisabled(0x33, 0x38, 0x3E);

constexpr Colors semantic{
    QColor(0x8A, 0xB4, 0xDC),   // accent (as text)
    QColor(0xA5, 0xC6, 0xE6),   // accentHover
    QColor(0x74, 0xC2, 0x7A),   // ok
    QColor(0xE0, 0xAA, 0x55),   // warn
    QColor(0xF0, 0x8A, 0x7B),   // error
    QColor(0xA3, 0xAA, 0xB3),   // muted
    QColor(0x6F, 0xAA, 0xF0)};  // other
} // namespace dark

std::optional<Scheme> g_applied;
bool g_appliedModern = false;
Preference g_requested = Preference::System;
Look g_look = Look::Classic;

struct Choice
{
    bool modern = false;
    Scheme scheme = Scheme::Light;
};

std::optional<Choice> envOverride()
{
    const QString v = qEnvironmentVariable("LOCALSTORAGE_THEME").trimmed().toLower();
    if (v == "dark")
        return Choice{false, Scheme::Dark};
    if (v == "light")
        return Choice{false, Scheme::Light};
    if (v == "classic")
        return Choice{false, g_requested == Preference::Dark    ? Scheme::Dark
                             : g_requested == Preference::Light ? Scheme::Light
                                                                : systemScheme()};
    if (v == "modern-light")
        return Choice{true, Scheme::Light};
    if (v == "modern-dark")
        return Choice{true, Scheme::Dark};
    if (v == "modern" || v == "modern-system")
        return Choice{true, systemScheme()};
    if (!v.isEmpty() && v != "system")
        qWarning().noquote() << "LOCALSTORAGE_THEME: unknown value" << v
                             << "(light|dark|system|classic|modern-light|modern-dark|modern)";
    return std::nullopt;
}

Choice choose()
{
    if (const auto e = envOverride())
        return *e;
    switch (g_look) {
    case Look::ModernLight:
        return {true, Scheme::Light};
    case Look::ModernDark:
        return {true, Scheme::Dark};
    case Look::ModernSystem:
        return {true, systemScheme()};
    case Look::Classic:
        break;
    }
    if (g_requested == Preference::Dark)
        return {false, Scheme::Dark};
    if (g_requested == Preference::Light)
        return {false, Scheme::Light};
    return {false, systemScheme()};
}

QString rgba(const QColor &c, double alpha)
{
    return QString("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}

// Like colorCss, but keeps a colour's own alpha.
QString css(const QColor &c)
{
    return c.alpha() == 255 ? colorCss(c) : rgba(c, std::round(c.alphaF() * 1000) / 1000);
}

QString classicSheet(Scheme s)
{
    if (s == Scheme::Light) {
        // Exactly the light sheet of version 1.1.
        return QString(R"(
        QPushButton#primary {
            background: %1; color: white; border: 1px solid %2;
            border-radius: 4px; padding: 7px 18px; font-weight: 600;
        }
        QPushButton#primary:hover { background: %2; }
        QPushButton#primary:pressed { background: #2C4459; }
        QPushButton#primary:disabled { background: #A3AEB8; border-color: #A3AEB8; }
        QLabel#setTitle { font-size: 16pt; font-weight: 600; }
        QLabel#sectionCaption { color: %3; }
        QLabel#hint { color: %3; }
        QFrame#progressPanel { border-top: 1px solid palette(mid); }
        QFrame#warningBox {
            background: rgba(168, 121, 47, 0.10); border: 1px solid rgba(168, 121, 47, 0.45);
            border-radius: 4px;
        }
        QFrame#errorBox {
            background: rgba(160, 73, 63, 0.08); border: 1px solid rgba(160, 73, 63, 0.45);
            border-radius: 4px;
        }
    )")
            .arg(colorCss(kLight.accent), colorCss(kLight.accentHover), colorCss(kLight.muted));
    }
    // Dark: the same rules in dark colours, plus a little more button padding (Fusion's buttons
    // are tighter than windowsvista's) and tooltips (the platform's tooltip may stay light).
    const Colors c = dark::semantic;
    return QString(R"(
        QPushButton { padding: 3px 10px; }
        QPushButton#primary {
            background: %1; color: white; border: 1px solid %1;
            border-radius: 4px; padding: 7px 18px; font-weight: 600;
        }
        QPushButton#primary:hover { background: %2; border-color: %2; }
        QPushButton#primary:pressed { background: %3; border-color: %3; }
        QPushButton#primary:disabled { background: %4; border-color: %4; color: %5; }
        QLabel#setTitle { font-size: 16pt; font-weight: 600; }
        QLabel#sectionCaption { color: %6; }
        QLabel#hint { color: %6; }
        QFrame#progressPanel { border-top: 1px solid palette(mid); }
        QFrame#warningBox {
            background: %7; border: 1px solid %8;
            border-radius: 4px;
        }
        QFrame#errorBox {
            background: %9; border: 1px solid %10;
            border-radius: 4px;
        }
        QToolTip { color: %11; background-color: %12; border: 1px solid %13; padding: 2px; }
    )")
        .arg(colorCss(dark::primary), colorCss(dark::primaryHover), colorCss(dark::primaryPressed),
             colorCss(dark::primaryDisabled), colorCss(dark::disabledText), colorCss(c.muted),
             rgba(c.warn, 0.12), rgba(c.warn, 0.45), rgba(c.error, 0.10))
        .arg(rgba(c.error, 0.45), colorCss(dark::text), colorCss(dark::tooltipBase),
             colorCss(dark::mid));
}

// ---------------------------------------------------------------------------------------------
// The modern look.

// Light and dark tokens. Contrast (WCAG, computed in tests/tst_theme.cpp): text, muted text,
// links and the semantic colours >= 4.5:1 on every surface and on the selection; disabled
// text >= 3:1; the focus ring, check box outlines and the selection bar >= 3:1.
Tokens lightTokens()
{
    Tokens t;
    t.window = QColor(0xF3, 0xF4, 0xF6);
    t.surface = QColor(0xFF, 0xFF, 0xFF);
    t.raised = QColor(0xFF, 0xFF, 0xFF);
    t.alternate = QColor(0xF8, 0xF9, 0xFA);
    t.text = QColor(0x1B, 0x1F, 0x24);
    t.textMuted = QColor(0x5A, 0x63, 0x6E);
    t.textDisabled = QColor(0x80, 0x87, 0x90);
    t.border = QColor(0xE1, 0xE4, 0xE8);
    t.borderStrong = QColor(0xCF, 0xD4, 0xDA);
    t.borderInput = QColor(0x80, 0x88, 0x92);
    t.control = QColor(0xFE, 0xFE, 0xFE);
    t.controlHover = QColor(0xF6, 0xF7, 0xF9);
    t.controlPressed = QColor(0xEE, 0xF0, 0xF3);
    t.controlDisabled = QColor(0xF0, 0xF1, 0xF3);
    t.hover = QColor(0x1B, 0x1F, 0x24, 13);     // 5 %
    t.pressed = QColor(0x1B, 0x1F, 0x24, 23);   // 9 %
    t.track = QColor(0xE1, 0xE4, 0xE8);
    t.scrollThumb = QColor(0x9A, 0xA1, 0xAA);
    t.accent = QColor(0x0F, 0x6C, 0xBD);
    t.accentHover = QColor(0x11, 0x5E, 0xA3);
    t.accentPressed = QColor(0x0E, 0x4F, 0x88);
    t.onAccent = QColor(0xFF, 0xFF, 0xFF);
    t.accentText = QColor(0x0B, 0x60, 0xA9);
    t.toggle = t.accent;
    t.toggleHover = t.accentHover;
    t.onToggle = t.onAccent;
    t.selection = QColor(0xE1, 0xED, 0xF9);
    t.selectionInactive = QColor(0xEA, 0xEC, 0xEF);
    t.semantic = Colors{t.accentText,
                        t.accentHover,
                        QColor(0x0E, 0x72, 0x0E),    // ok
                        QColor(0x90, 0x55, 0x00),    // warn
                        QColor(0xC0, 0x2B, 0x1D),    // error
                        t.textMuted,                 // muted
                        QColor(0x4F, 0x4A, 0xB8)};   // other: indigo, apart from the accent
    return t;
}

Tokens darkTokens()
{
    Tokens t;
    t.window = QColor(0x1E, 0x1F, 0x22);
    t.surface = QColor(0x29, 0x2A, 0x2E);
    t.raised = QColor(0x2E, 0x30, 0x34);
    t.alternate = QColor(0x2D, 0x2E, 0x32);
    t.text = QColor(0xEC, 0xED, 0xEF);
    t.textMuted = QColor(0xA9, 0xAF, 0xB7);
    t.textDisabled = QColor(0x7E, 0x84, 0x8C);
    t.border = QColor(0x37, 0x39, 0x3E);
    t.borderStrong = QColor(0x46, 0x49, 0x4F);
    t.borderInput = QColor(0x8C, 0x92, 0x9B);
    t.control = QColor(0x31, 0x32, 0x37);
    t.controlHover = QColor(0x38, 0x3A, 0x3F);
    t.controlPressed = QColor(0x2C, 0x2D, 0x31);
    t.controlDisabled = QColor(0x27, 0x28, 0x2B);
    t.hover = QColor(0xFF, 0xFF, 0xFF, 15);     // 6 %
    t.pressed = QColor(0xFF, 0xFF, 0xFF, 10);   // 4 %
    t.track = QColor(0x3C, 0x3E, 0x44);
    t.scrollThumb = QColor(0x75, 0x7B, 0x84);
    t.accent = QColor(0x1A, 0x64, 0xAD);
    t.accentHover = QColor(0x22, 0x70, 0xBC);
    t.accentPressed = QColor(0x16, 0x55, 0x93);
    t.onAccent = QColor(0xFF, 0xFF, 0xFF);
    t.accentText = QColor(0x62, 0xAB, 0xF5);
    // Check marks and progress: the light accent (the dark fill hardly shows on dark).
    t.toggle = t.accentText;
    t.toggleHover = QColor(0x86, 0xBF, 0xF8);
    t.onToggle = t.window;
    t.selection = QColor(0x23, 0x3A, 0x55);
    t.selectionInactive = QColor(0x34, 0x36, 0x3B);
    t.semantic = Colors{t.accentText,
                        QColor(0x86, 0xBF, 0xF8),
                        QColor(0x6C, 0xCB, 0x6C),    // ok
                        QColor(0xE3, 0xA9, 0x4F),    // warn
                        QColor(0xF4, 0x8C, 0x84),    // error
                        t.textMuted,                 // muted
                        QColor(0xA9, 0xA6, 0xF7)};   // other
    return t;
}

// A chevron (arrows of combo boxes, spin boxes, menus, tree branches).
void drawChevron(QPainter *p, const QRectF &r, Qt::ArrowType a, const QColor &c)
{
    const qreal s = qBound<qreal>(3.0, qMin(r.width(), r.height()) * 0.25, 4.5);
    const qreal h = s / 2;
    const QPointF m = r.center();
    QPainterPath path;
    switch (a) {
    case Qt::DownArrow:
        path.moveTo(m.x() - s, m.y() - h);
        path.lineTo(m.x(), m.y() + h);
        path.lineTo(m.x() + s, m.y() - h);
        break;
    case Qt::UpArrow:
        path.moveTo(m.x() - s, m.y() + h);
        path.lineTo(m.x(), m.y() - h);
        path.lineTo(m.x() + s, m.y() + h);
        break;
    case Qt::RightArrow:
        path.moveTo(m.x() - h, m.y() - s);
        path.lineTo(m.x() + h, m.y());
        path.lineTo(m.x() - h, m.y() + s);
        break;
    default:
        path.moveTo(m.x() + h, m.y() - s);
        path.lineTo(m.x() - h, m.y());
        path.lineTo(m.x() + h, m.y() + s);
        break;
    }
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    p->drawPath(path);
    p->restore();
}

// The arrow images of the style sheet (it draws sub-control arrows from images only), for
// the look in use: in a folder of this process, removed when it ends.
QString iconDir()
{
    static QTemporaryDir dir(QDir::tempPath() + "/LocalStorage-theme-XXXXXX");
    return QDir::fromNativeSeparators(dir.path());
}

void writeIcons(const Tokens &t)
{
    const struct
    {
        const char *name;
        Qt::ArrowType arrow;
        QColor color;
    } icons[] = {{"down", Qt::DownArrow, t.textMuted},
                 {"down-off", Qt::DownArrow, t.textDisabled},
                 {"up", Qt::UpArrow, t.textMuted},
                 {"up-off", Qt::UpArrow, t.textDisabled}};
    for (const auto &i : icons)
        for (int scale : {1, 2, 3}) {
            // 10 x 10 logical; @2x and @3x for high DPI (QIcon picks them).
            QImage img(QSize(10, 10) * scale, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.scale(scale, scale);
            drawChevron(&p, QRectF(0, 0, 10, 10), i.arrow, i.color);
            p.end();
            const QString suffix = scale > 1 ? QString("@%1x").arg(scale) : QString();
            img.save(iconDir() + "/" + i.name + suffix + ".png");
        }
}

// One style sheet for both variants: $name is replaced by the token of that name.
const char *kModernSheet = R"(
QLabel#setTitle { font-size: 16pt; font-weight: 600; $titleFamily }
QLabel#sectionCaption { color: $textMuted; }
QLabel#hint { color: $textMuted; }

QPushButton {
    background: $control; color: $text; border: 1px solid $borderStrong;
    border-radius: 6px; padding: 5px 14px; min-height: 16px;
}
QPushButton:hover { background: $controlHover; }
QPushButton:pressed { background: $controlPressed; color: $textMuted; }
QPushButton:disabled { background: $controlDisabled; color: $textDisabled; border-color: $border; }
QPushButton#primary {
    background: $accent; color: $onAccent; border: 1px solid $accent;
    padding: 5px 18px; font-weight: 600;
}
QPushButton#primary:hover { background: $accentHover; border-color: $accentHover; }
QPushButton#primary:pressed { background: $accentPressed; border-color: $accentPressed; }
QPushButton#primary:disabled {
    background: $controlDisabled; border-color: $border; color: $textDisabled;
}
QDialogButtonBox QPushButton { min-width: 64px; }

QToolButton {
    background: $control; color: $text; border: 1px solid $borderStrong;
    border-radius: 6px; padding: 5px 10px;
}
QToolButton:hover { background: $controlHover; }
QToolButton:pressed, QToolButton:checked { background: $controlPressed; }
QToolButton:disabled { background: $controlDisabled; color: $textDisabled; border-color: $border; }
QToolButton[popupMode="InstantPopup"], QToolButton[popupMode="MenuButtonPopup"] {
    padding-right: 24px;
}
QToolButton::menu-indicator {
    subcontrol-origin: padding; subcontrol-position: center right; width: 10px; height: 10px;
    right: 8px;
}
QToolButton::menu-button { border: none; width: 18px; }
QToolButton:focus { border: 2px solid $accentText; padding: 4px 9px; }
QToolButton[popupMode="InstantPopup"]:focus, QToolButton[popupMode="MenuButtonPopup"]:focus {
    padding-right: 23px;
}
QToolBar {
    background: $window; border: none; border-bottom: 1px solid $border;
    padding: 6px 10px; spacing: 4px;
}
QToolBar QToolButton { background: transparent; border-color: transparent; padding: 5px 12px; }
QToolBar QToolButton:hover { background: $hover; }
QToolBar QToolButton:pressed { background: $pressed; }
QToolBar::separator { background: $border; width: 1px; height: 1px; margin: 6px 6px; }

QLineEdit, QAbstractSpinBox, QComboBox {
    background: $surface; color: $text; border: 1px solid $borderStrong;
    border-bottom-color: $borderInput; border-radius: 6px; padding: 4px 8px; min-height: 18px;
    selection-background-color: $accent; selection-color: $onAccent;
}
QLineEdit:hover, QAbstractSpinBox:hover, QComboBox:hover { background: $controlHover; }
QLineEdit:focus, QAbstractSpinBox:focus, QComboBox:focus {
    background: $surface; border: 2px solid $accentText; padding: 3px 7px;
}
QLineEdit:disabled, QAbstractSpinBox:disabled, QComboBox:disabled {
    background: $controlDisabled; color: $textDisabled; border-color: $border;
}
QComboBox { padding-right: 28px; }
QComboBox:focus { padding-right: 27px; }
QComboBox::drop-down {
    subcontrol-origin: border; subcontrol-position: center right; width: 28px; border: none;
}
QComboBox::down-arrow { image: url("$icons/down.png"); width: 10px; height: 10px; }
QComboBox::down-arrow:disabled { image: url("$icons/down-off.png"); }
QComboBoxPrivateContainer { background: $raised; border: 1px solid $borderStrong; }
QComboBox QAbstractItemView {
    background: $raised; border: none; border-radius: 0px; padding: 2px;
    selection-background-color: $selection; selection-color: $text;
}
QAbstractSpinBox { padding-right: 24px; }
QAbstractSpinBox:focus { padding-right: 23px; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button {
    subcontrol-origin: border; width: 20px; border: none; border-radius: 4px; background: transparent;
}
QAbstractSpinBox::up-button { subcontrol-position: top right; margin: 3px 3px 0px 0px; }
QAbstractSpinBox::down-button { subcontrol-position: bottom right; margin: 0px 3px 3px 0px; }
QAbstractSpinBox::up-button:hover, QAbstractSpinBox::down-button:hover { background: $hover; }
QAbstractSpinBox::up-button:pressed, QAbstractSpinBox::down-button:pressed { background: $pressed; }
QAbstractSpinBox::up-arrow { image: url("$icons/up.png"); width: 10px; height: 10px; }
QAbstractSpinBox::down-arrow { image: url("$icons/down.png"); width: 10px; height: 10px; }
QAbstractSpinBox::up-arrow:disabled, QAbstractSpinBox::up-arrow:off { image: url("$icons/up-off.png"); }
QAbstractSpinBox::down-arrow:disabled, QAbstractSpinBox::down-arrow:off {
    image: url("$icons/down-off.png");
}

QCheckBox, QRadioButton { spacing: 8px; min-height: 24px; padding: 0px 2px 0px 4px; }

QAbstractItemView {
    background: $surface; alternate-background-color: $alternate; color: $text;
    border: 1px solid $border; border-radius: 8px; padding: 3px;
}
QListView[frameShape="NoFrame"] { background: $window; border: none; padding: 4px 0px 0px 0px; }
QAbstractItemView:disabled { color: $textDisabled; }
QHeaderView { background: transparent; border: none; border-radius: 0px; padding: 0px; }
QHeaderView::section {
    background: $surface; color: $textMuted; border: none; border-bottom: 1px solid $border;
    border-right: 1px solid $border; padding: 5px 8px; font-weight: 600;
}
QHeaderView::section:last { border-right: none; }
QHeaderView::section:vertical { border-right: 1px solid $border; padding: 2px 6px; }
QHeaderView::section:hover { background: $alternate; }
QTableView { gridline-color: $border; selection-background-color: $selection; selection-color: $text; }
QTableCornerButton::section { background: $surface; border: none; border-bottom: 1px solid $border; }
QAbstractScrollArea::corner { background: transparent; border: none; }
QPlainTextEdit, QTextEdit {
    background: $surface; color: $text; border: 1px solid $borderStrong; border-radius: 6px;
    padding: 2px; selection-background-color: $accent; selection-color: $onAccent;
}
QPlainTextEdit:focus, QTextEdit:focus { border-color: $accentText; }

QGroupBox {
    background: $surface; border: 1px solid $border; border-radius: 8px;
    margin-top: 24px; padding: 6px 4px 2px 4px;
}
QGroupBox::title {
    subcontrol-origin: margin; subcontrol-position: top left; left: 2px; top: 0px;
    padding: 0px 0px 0px 0px; color: $text; font-weight: 600;
}

QTabWidget::pane {
    background: $surface; border: 1px solid $border; border-radius: 8px; top: -1px;
}
QTabBar::tab {
    background: transparent; color: $textMuted; border: none;
    border-bottom: 2px solid transparent; padding: 6px 12px; margin-right: 2px;
}
QTabBar::tab:hover { color: $text; background: $hover; border-top-left-radius: 6px; border-top-right-radius: 6px; }
QTabBar::tab:selected { color: $text; border-bottom: 2px solid $accentText; }
QTabBar::tab:disabled { color: $textDisabled; }

QProgressBar {
    background: $track; border: none; border-radius: 3px; color: $text; text-align: center;
}
QProgressBar::chunk { background: $toggle; border-radius: 3px; }

QMenu {
    background: $raised; color: $text; border: 1px solid $borderStrong; border-radius: 8px;
    padding: 4px;
}
QMenu::item {
    background: transparent; padding: 6px 24px 6px 12px; border-radius: 4px; margin: 0px;
}
QMenu::item:selected { background: $hover; color: $text; }
QMenu::item:disabled { color: $textDisabled; background: transparent; }
QMenu::separator { height: 1px; background: $border; margin: 4px 8px; }
QMenu::icon { padding-left: 8px; }

QToolTip {
    background: $raised; color: $text; border: 1px solid $borderStrong; border-radius: 6px;
    padding: 4px 8px;
}

QStatusBar { background: $window; color: $textMuted; border-top: 1px solid $border; }
QStatusBar::item { border: none; }
QStatusBar QLabel { color: $textMuted; padding: 2px 6px; }

QFrame#progressPanel { background: $surface; border: none; border-top: 1px solid $border; }
QFrame#warningBox { background: $warnBg; border: 1px solid $warnBorder; border-radius: 8px; }
QFrame#errorBox { background: $errorBg; border: 1px solid $errorBorder; border-radius: 8px; }
)";

// The font family of titles: Segoe UI Variable Display (Windows 11) if present.
QString titleFamilyCss()
{
    const QStringList fams = QFontDatabase::families();
    if (fams.contains("Segoe UI Variable Display"))
        return QStringLiteral("font-family: \"Segoe UI Variable Display\";");
    return QString();
}

QString modernSheet(Scheme s)
{
    const Tokens t = modernTokens(s);
    const bool light = s == Scheme::Light;
    QColor warnBg = t.semantic.warn, warnBorder = t.semantic.warn;
    QColor errorBg = t.semantic.error, errorBorder = t.semantic.error;
    warnBg.setAlphaF(light ? 0.08 : 0.12);
    warnBorder.setAlphaF(0.40);
    errorBg.setAlphaF(light ? 0.07 : 0.11);
    errorBorder.setAlphaF(0.40);
    const QHash<QString, QString> v{
        {"window", css(t.window)},
        {"surface", css(t.surface)},
        {"raised", css(t.raised)},
        {"alternate", css(t.alternate)},
        {"text", css(t.text)},
        {"textMuted", css(t.textMuted)},
        {"textDisabled", css(t.textDisabled)},
        {"border", css(t.border)},
        {"borderStrong", css(t.borderStrong)},
        {"borderInput", css(t.borderInput)},
        {"control", css(t.control)},
        {"controlHover", css(t.controlHover)},
        {"controlPressed", css(t.controlPressed)},
        {"controlDisabled", css(t.controlDisabled)},
        {"hover", css(t.hover)},
        {"pressed", css(t.pressed)},
        {"track", css(t.track)},
        {"accent", css(t.accent)},
        {"accentHover", css(t.accentHover)},
        {"accentPressed", css(t.accentPressed)},
        {"onAccent", css(t.onAccent)},
        {"toggle", css(t.toggle)},
        {"accentText", css(t.accentText)},
        {"selection", css(t.selection)},
        {"warnBg", css(warnBg)},
        {"warnBorder", css(warnBorder)},
        {"errorBg", css(errorBg)},
        {"errorBorder", css(errorBorder)},
        {"titleFamily", titleFamilyCss()},
        {"icons", iconDir()},
    };
    QString out;
    const QString src = QString::fromLatin1(kModernSheet);
    static const QRegularExpression re("\\$([A-Za-z]+)");
    qsizetype last = 0;
    for (auto it = re.globalMatch(src); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += QStringView(src).mid(last, m.capturedStart() - last);
        const auto hit = v.constFind(m.captured(1));
        Q_ASSERT_X(hit != v.constEnd(), "modernSheet", qPrintable(m.captured(1)));
        out += hit != v.constEnd() ? *hit : QString();
        last = m.capturedEnd();
    }
    out += QStringView(src).mid(last);
    return out;
}

// What QSS cannot express: check box and radio indicators, arrows, the rounded selection
// pill of item views with its accent bar, slim scroll bars that widen on hover, the
// keyboard focus ring, splitter hairlines, row heights, spacing and layout margins.
class ModernStyle : public QProxyStyle
{
public:
    explicit ModernStyle(const Tokens &t) : QProxyStyle(QStyleFactory::create("Fusion")), m_t(t)
    {
    }

    QPalette standardPalette() const override
    {
        return m_palette;
    }

    void setPaletteCopy(const QPalette &p)
    {
        m_palette = p;
    }

    int pixelMetric(PixelMetric m, const QStyleOption *o, const QWidget *w) const override
    {
        switch (m) {
        case PM_ScrollBarExtent:
            return 12;
        case PM_ScrollBarSliderMin:
            return 28;
        case PM_SplitterWidth:
            return 6;
        case PM_IndicatorWidth:
        case PM_IndicatorHeight:
        case PM_ExclusiveIndicatorWidth:
        case PM_ExclusiveIndicatorHeight:
            return 18;
        case PM_CheckBoxLabelSpacing:
        case PM_RadioButtonLabelSpacing:
            return 8;
        case PM_LayoutHorizontalSpacing:
        case PM_LayoutVerticalSpacing:
            return 8;
        case PM_LayoutLeftMargin:
        case PM_LayoutTopMargin:
        case PM_LayoutRightMargin:
        case PM_LayoutBottomMargin:
            return w && w->isWindow() ? 16 : 12;
        case PM_TreeViewIndentation:
            return 20;
        case PM_ButtonShiftHorizontal:
        case PM_ButtonShiftVertical:
            return 0;
        case PM_MenuButtonIndicator:
            return 12;
        default:
            return QProxyStyle::pixelMetric(m, o, w);
        }
    }

    int styleHint(StyleHint h, const QStyleOption *o, const QWidget *w,
                  QStyleHintReturn *r) const override
    {
        switch (h) {
        case SH_ItemView_ShowDecorationSelected:
            return 1;
        case SH_EtchDisabledText:
        case SH_DitherDisabledText:
            return 0;
        case SH_DialogButtonBox_ButtonsHaveIcons:
            return 0;
        case SH_ItemView_PaintAlternatingRowColorsForEmptyArea:
            return 0;
        case SH_ComboBox_Popup:
            return 0;
        case SH_ToolTipLabel_Opacity:
            return 255;
        default:
            return QProxyStyle::styleHint(h, o, w, r);
        }
    }

    QSize sizeFromContents(ContentsType ct, const QStyleOption *o, const QSize &s,
                           const QWidget *w) const override
    {
        QSize sz = QProxyStyle::sizeFromContents(ct, o, s, w);
        switch (ct) {
        case CT_ItemViewItem:
            // Airy rows: >= 28 px in lists and trees, the 4 px rhythm.
            if (!qobject_cast<const QTableView *>(w))
                sz.setHeight(qMax(sz.height() + 8, 28));
            break;
        default:
            break;
        }
        return sz;
    }

    QRect subElementRect(SubElement se, const QStyleOption *o, const QWidget *w) const override
    {
        QRect r = QProxyStyle::subElementRect(se, o, w);
        // Plain lists: room on the left for the accent bar of the selection (trees have it in
        // their branch area, tables have no bar).
        const auto *list = qobject_cast<const QListView *>(w);
        if (list && list->viewMode() == QListView::ListMode && r.isValid()) {
            constexpr int kBar = 8;
            if (se == SE_ItemViewItemText)
                r.setLeft(r.left() + kBar);
            else if (se == SE_ItemViewItemDecoration || se == SE_ItemViewItemCheckIndicator)
                r.translate(kBar, 0);
        }
        return r;
    }

    QRect subControlRect(ComplexControl cc, const QStyleOptionComplex *o, SubControl sc,
                         const QWidget *w) const override
    {
        if (cc == CC_ScrollBar)
            if (const auto *sb = qstyleoption_cast<const QStyleOptionSlider *>(o))
                return scrollBarRect(sb, sc);
        return QProxyStyle::subControlRect(cc, o, sc, w);
    }

    void drawPrimitive(PrimitiveElement pe, const QStyleOption *o, QPainter *p,
                       const QWidget *w) const override
    {
        switch (pe) {
        case PE_IndicatorCheckBox:
            drawCheck(o, p, false);
            return;
        case PE_IndicatorRadioButton:
            drawCheck(o, p, true);
            return;
        case PE_IndicatorMenuCheckMark:
            drawTick(p, QRectF(o->rect), textColor(o), 1.6);
            return;
        case PE_IndicatorArrowDown:
        case PE_IndicatorArrowUp:
        case PE_IndicatorArrowLeft:
        case PE_IndicatorArrowRight:
        case PE_IndicatorSpinUp:
        case PE_IndicatorSpinDown:
        case PE_IndicatorSpinPlus:
        case PE_IndicatorSpinMinus: {
            const Qt::ArrowType a = pe == PE_IndicatorArrowDown || pe == PE_IndicatorSpinDown
                                            || pe == PE_IndicatorSpinMinus
                                        ? Qt::DownArrow
                                    : pe == PE_IndicatorArrowLeft  ? Qt::LeftArrow
                                    : pe == PE_IndicatorArrowRight ? Qt::RightArrow
                                                                   : Qt::UpArrow;
            QColor c = (o->state & State_Enabled) ? m_t.textMuted : m_t.textDisabled;
            if (qobject_cast<const QMenu *>(w) && (o->state & State_Enabled))
                c = m_t.text;
            drawChevron(p, QRectF(o->rect), a, c);
            return;
        }
        case PE_IndicatorBranch:
            if (o->state & State_Children)
                drawChevron(p, QRectF(o->rect).translated(1, 0),
                            (o->state & State_Open) ? Qt::DownArrow : Qt::RightArrow,
                            m_t.textMuted);
            return;
        case PE_PanelItemViewRow:
            drawItemRow(o, p, w);
            return;
        case PE_PanelItemViewItem:
            drawItemPanel(o, p, w);
            return;
        case PE_FrameFocusRect:
            drawFocus(o, p, w);
            return;
        default:
            break;
        }
        QProxyStyle::drawPrimitive(pe, o, p, w);
    }

    void drawControl(ControlElement ce, const QStyleOption *o, QPainter *p,
                     const QWidget *w) const override
    {
        if (ce == CE_Splitter) {
            // A hairline in the middle of the handle; the accent while dragged or hovered.
            const bool hot = o->state & (State_MouseOver | State_Sunken);
            const QRectF r(o->rect);
            p->save();
            if (o->state & State_Horizontal)   // handle of a horizontal splitter: vertical line
                p->fillRect(QRectF(r.center().x() - (hot ? 1 : 0.5), r.top(), hot ? 2 : 1,
                                   r.height()),
                            hot ? m_t.accentText : m_t.border);
            else
                p->fillRect(QRectF(r.left(), r.center().y() - (hot ? 1 : 0.5), r.width(),
                                   hot ? 2 : 1),
                            hot ? m_t.accentText : m_t.border);
            p->restore();
            return;
        }
        QProxyStyle::drawControl(ce, o, p, w);
    }

    void drawComplexControl(ComplexControl cc, const QStyleOptionComplex *o, QPainter *p,
                            const QWidget *w) const override
    {
        if (cc == CC_ScrollBar)
            if (const auto *sb = qstyleoption_cast<const QStyleOptionSlider *>(o)) {
                drawScrollBar(sb, p);
                return;
            }
        QProxyStyle::drawComplexControl(cc, o, p, w);
    }

    void polish(QWidget *w) override
    {
        QProxyStyle::polish(w);
        if (auto *view = qobject_cast<QAbstractItemView *>(w))
            view->viewport()->setAttribute(Qt::WA_Hover);
        else if (qobject_cast<QScrollBar *>(w))
            w->setAttribute(Qt::WA_Hover);
        else if (auto *bar = qobject_cast<QProgressBar *>(w)) {
            // Thin bars without text, unless the widget has a height of its own.
            if (!bar->isTextVisible() && bar->orientation() == Qt::Horizontal
                && bar->minimumHeight() == 0 && bar->maximumHeight() == QWIDGETSIZE_MAX)
                bar->setMaximumHeight(6);
        }
        // Rounded popups: their corners must be transparent, which needs a translucent
        // native window (set before it is created) and no rectangular system shadow.
        if ((qobject_cast<QMenu *>(w) || w->inherits("QTipLabel"))
            && !w->testAttribute(Qt::WA_WState_Created)) {
            w->setAttribute(Qt::WA_TranslucentBackground);
            w->setWindowFlags(w->windowFlags() | Qt::FramelessWindowHint
                              | Qt::NoDropShadowWindowHint);
        }
    }
    using QProxyStyle::polish;

private:
    Tokens m_t;
    QPalette m_palette;

    QColor textColor(const QStyleOption *o) const
    {
        return (o->state & State_Enabled) ? m_t.text : m_t.textDisabled;
    }

    static void drawTick(QPainter *p, const QRectF &r, const QColor &c, qreal width)
    {
        const qreal s = qMin(r.width(), r.height());
        const QRectF b(r.center().x() - s / 2, r.center().y() - s / 2, s, s);
        QPainterPath tick;
        tick.moveTo(b.left() + s * 0.24, b.top() + s * 0.52);
        tick.lineTo(b.left() + s * 0.43, b.top() + s * 0.70);
        tick.lineTo(b.left() + s * 0.77, b.top() + s * 0.32);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(c, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        p->drawPath(tick);
        p->restore();
    }

    void drawCheck(const QStyleOption *o, QPainter *p, bool radio) const
    {
        const bool on = o->state & (State_On | State_NoChange);
        const bool enabled = o->state & State_Enabled;
        const bool hover = enabled && (o->state & State_MouseOver);
        const bool down = enabled && (o->state & State_Sunken);
        const qreal s = qMin(o->rect.width(), o->rect.height());
        const QRectF box = QRectF(o->rect.center().x() - s / 2 + 0.5, o->rect.center().y() - s / 2 + 0.5, s, s)
                               .adjusted(0.5, 0.5, -1.5, -1.5);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (on) {
            const QColor fill = !enabled ? m_t.textDisabled
                                : down   ? m_t.toggle.darker(115)
                                : hover  ? m_t.toggleHover
                                         : m_t.toggle;
            p->setPen(QPen(fill, 1));
            p->setBrush(fill);
        } else {
            p->setPen(QPen(enabled ? m_t.borderInput : m_t.textDisabled, 1));
            p->setBrush(!enabled ? m_t.controlDisabled : down ? m_t.controlPressed
                                                       : hover ? m_t.controlHover
                                                               : m_t.surface);
        }
        if ((o->state & State_HasFocus) && (o->state & State_KeyboardFocusChange)) {
            // The keyboard focus ring around the indicator.
            p->save();
            p->setPen(QPen(m_t.accentText, 2));
            p->setBrush(Qt::NoBrush);
            const QRectF ring = box.adjusted(-3, -3, 3, 3);
            if (radio)
                p->drawEllipse(ring);
            else
                p->drawRoundedRect(ring, 6, 6);
            p->restore();
        }
        if (radio)
            p->drawEllipse(box);
        else
            p->drawRoundedRect(box, 4, 4);
        if (on) {
            const QColor mark = enabled ? m_t.onToggle : m_t.controlDisabled;
            if (radio) {
                p->setPen(Qt::NoPen);
                p->setBrush(mark);
                const qreal r = box.width() * (hover ? 0.24 : 0.20);
                p->drawEllipse(box.center(), r, r);
            } else if (o->state & State_NoChange) {
                p->setPen(QPen(mark, 1.8, Qt::SolidLine, Qt::RoundCap));
                p->drawLine(QPointF(box.left() + box.width() * 0.28, box.center().y()),
                            QPointF(box.right() - box.width() * 0.28, box.center().y()));
            } else {
                drawTick(p, box, mark, 1.8);
            }
        }
        p->restore();
    }

    // The row of an item view as one shape: each piece (branch area, cells) paints its own
    // part of it, clipped, so the pieces join into one rounded pill.
    static QRectF rowPill(const QRect &cell, const QWidget *w)
    {
        QRect r = cell;
        if (const auto *view = qobject_cast<const QAbstractItemView *>(w)) {
            r.setLeft(0);
            r.setRight(qMax(view->viewport()->width(), cell.right() + 1) - 1);
        }
        return QRectF(r).adjusted(3, 1, -3, -1);
    }

    static bool isTable(const QWidget *w)
    {
        return qobject_cast<const QTableView *>(w);
    }

    // Keyboard focus on this row of a list or tree.
    static bool rowHasKeyboardFocus(const QStyleOption *o, const QWidget *w)
    {
        const auto *view = qobject_cast<const QAbstractItemView *>(w);
        if (!view || !view->hasFocus() || !view->window()->testAttribute(Qt::WA_KeyboardFocusChange))
            return false;
        const QModelIndex cur = view->currentIndex();
        if (!cur.isValid())
            return false;
        const QModelIndex here = view->indexAt(o->rect.center());
        return here.isValid() && here.row() == cur.row() && here.parent() == cur.parent();
    }

    void paintPill(const QStyleOption *o, QPainter *p, const QWidget *w, bool selected,
                   bool hover) const
    {
        const bool focus = rowHasKeyboardFocus(o, w);
        if (!selected && !hover && !focus)
            return;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setClipRect(o->rect, Qt::IntersectClip);
        if (isTable(w)) {
            QColor c = selected ? o->palette.color(QPalette::Highlight) : m_t.hover;
            if (selected && hover)
                c = c.darker(m_t.window.lightness() > 128 ? 104 : 90);
            p->fillRect(o->rect, c);
            p->restore();
            return;
        }
        const QRectF pill = rowPill(o->rect, w);
        if (selected) {
            QColor c = o->palette.color(QPalette::Highlight);
            if (hover)
                c = m_t.window.lightness() > 128 ? c.darker(104) : c.lighter(112);
            p->setPen(Qt::NoPen);
            p->setBrush(c);
            p->drawRoundedRect(pill, 4, 4);
            // The accent bar on the left, Windows 11 lists.
            const qreal bh = qMin<qreal>(16, pill.height() - 10);
            p->setBrush(m_t.accentText);
            p->drawRoundedRect(QRectF(pill.left() + 1, pill.center().y() - bh / 2, 3, bh), 1.5,
                               1.5);
        } else if (hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(m_t.hover);
            p->drawRoundedRect(pill, 4, 4);
        }
        if (focus) {
            p->setPen(QPen(m_t.accentText, 2));
            p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(pill.adjusted(1, 1, -1, -1), 4, 4);
        }
        p->restore();
    }

    void drawItemRow(const QStyleOption *o, QPainter *p, const QWidget *w) const
    {
        const auto *vo = qstyleoption_cast<const QStyleOptionViewItem *>(o);
        if (!vo)
            return;
        if (vo->features & QStyleOptionViewItem::Alternate)
            p->fillRect(vo->rect, vo->palette.brush(QPalette::AlternateBase));
        // Only the branch area of a tree (left of its first cell) is painted here; the cells
        // paint in drawItemPanel.
        const auto *tree = qobject_cast<const QTreeView *>(w);
        if (!tree)
            return;
        const QModelIndex idx = tree->indexAt(vo->rect.center());
        if (idx.isValid() && vo->rect.right() < tree->visualRect(idx).left())
            paintPill(o, p, w, vo->state & State_Selected,
                      (vo->state & State_Enabled) && (vo->state & State_MouseOver));
    }

    void drawItemPanel(const QStyleOption *o, QPainter *p, const QWidget *w) const
    {
        const auto *vo = qstyleoption_cast<const QStyleOptionViewItem *>(o);
        if (!vo)
            return;
        if (vo->backgroundBrush.style() != Qt::NoBrush)
            p->fillRect(vo->rect, vo->backgroundBrush);
        const bool enabled = vo->state & State_Enabled;
        paintPill(o, p, w, vo->state & State_Selected,
                  enabled && (vo->state & State_MouseOver));
    }

    void drawFocus(const QStyleOption *o, QPainter *p, const QWidget *w) const
    {
        // Items: the ring is part of the row (drawItemPanel). Others: keyboard focus only.
        if ((o->state & State_Item) || qobject_cast<const QAbstractItemView *>(w))
            return;
        if (!(o->state & State_KeyboardFocusChange) || !w)
            return;
        // Check boxes and radio buttons: around the indicator (drawCheck).
        if (w->inherits("QCheckBox") || w->inherits("QRadioButton"))
            return;
        const bool primary = w->objectName() == QLatin1String("primary");
        const QRectF r(w->rect());
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setBrush(Qt::NoBrush);
        const qreal radius = 6;
        if (primary) {
            // On the accent fill: a ring in the text colour with an inner line of the fill's text.
            p->setPen(QPen(m_t.text, 2));
            p->drawRoundedRect(r.adjusted(1, 1, -1, -1), radius, radius);
            p->setPen(QPen(m_t.onAccent, 1));
            p->drawRoundedRect(r.adjusted(2.5, 2.5, -2.5, -2.5), radius - 2, radius - 2);
        } else {
            p->setPen(QPen(m_t.accentText, 2));
            p->drawRoundedRect(r.adjusted(1, 1, -1, -1), radius, radius);
        }
        p->restore();
    }

    QRect scrollBarRect(const QStyleOptionSlider *sb, SubControl sc) const
    {
        const bool horiz = sb->orientation == Qt::Horizontal;
        const QRect r = sb->rect;
        const int pad = 2;
        const int len = (horiz ? r.width() : r.height()) - 2 * pad;
        const int range = sb->maximum - sb->minimum;
        const int minLen = qMin(len, pixelMetric(PM_ScrollBarSliderMin, sb, nullptr));
        int sliderLen = range > 0 ? int(qint64(sb->pageStep) * len / (range + sb->pageStep)) : len;
        sliderLen = qBound(minLen, sliderLen, len);
        const int pos = range > 0 ? sliderPositionFromValue(sb->minimum, sb->maximum,
                                                            sb->sliderPosition, len - sliderLen,
                                                            sb->upsideDown)
                                  : 0;
        auto span = [&](int from, int length) {
            return horiz ? QRect(r.x() + pad + from, r.y(), length, r.height())
                         : QRect(r.x(), r.y() + pad + from, r.width(), length);
        };
        QRect out;
        switch (sc) {
        case SC_ScrollBarSubLine:
        case SC_ScrollBarAddLine:
        case SC_ScrollBarFirst:
        case SC_ScrollBarLast:
            return QRect();
        case SC_ScrollBarGroove:
            out = span(0, len);
            break;
        case SC_ScrollBarSlider:
            out = span(pos, sliderLen);
            break;
        case SC_ScrollBarSubPage:
            out = span(0, pos);
            break;
        case SC_ScrollBarAddPage:
            out = span(pos + sliderLen, len - pos - sliderLen);
            break;
        default:
            return QRect();
        }
        return visualRect(sb->direction, r, out);
    }

    void drawScrollBar(const QStyleOptionSlider *sb, QPainter *p) const
    {
        const bool horiz = sb->orientation == Qt::Horizontal;
        const bool enabled = sb->state & State_Enabled;
        const bool hover = enabled && (sb->state & State_MouseOver);
        const bool dragging = enabled && (sb->state & State_Sunken)
                              && (sb->activeSubControls & SC_ScrollBarSlider);
        const bool wide = hover || dragging;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const qreal thick = wide ? 8 : 4;
        auto across = [&](const QRect &along) {
            const QRectF a(along);
            return horiz ? QRectF(a.left(), a.center().y() - thick / 2, a.width(), thick)
                         : QRectF(a.center().x() - thick / 2, a.top(), thick, a.height());
        };
        if (wide) {
            QColor track = m_t.track;
            track.setAlphaF(0.6);
            p->setPen(Qt::NoPen);
            p->setBrush(track);
            const QRectF g = across(scrollBarRect(sb, SC_ScrollBarGroove));
            p->drawRoundedRect(g, thick / 2, thick / 2);
        }
        if (sb->maximum > sb->minimum && enabled) {
            const QRectF s = across(scrollBarRect(sb, SC_ScrollBarSlider));
            p->setPen(Qt::NoPen);
            p->setBrush(dragging ? m_t.text : wide ? m_t.textMuted : m_t.scrollThumb);
            p->drawRoundedRect(s, thick / 2, thick / 2);
        }
        p->restore();
    }
};
} // namespace

QString colorCss(const QColor &c)
{
    return c.name(QColor::HexRgb);
}

void request(Preference p)
{
    if (g_applied)
        qWarning("theme::request() after theme::apply() has no effect until restart");
    g_requested = p;
}

void requestLook(Look l)
{
    if (g_applied)
        qWarning("theme::requestLook() after theme::apply() has no effect until restart");
    g_look = l;
}

QString lookKey(Look l)
{
    switch (l) {
    case Look::ModernLight:
        return QStringLiteral("modern-light");
    case Look::ModernDark:
        return QStringLiteral("modern-dark");
    case Look::ModernSystem:
        return QStringLiteral("modern-system");
    case Look::Classic:
        break;
    }
    return QStringLiteral("classic");
}

Look lookFromKey(const QString &key)
{
    const QString k = key.trimmed().toLower();
    for (Look l : {Look::ModernLight, Look::ModernDark, Look::ModernSystem})
        if (k == lookKey(l))
            return l;
    return Look::Classic;
}

Scheme systemScheme()
{
    // styleHints() needs the platform theme, i.e. a QGuiApplication; after apply() it reports
    // the scheme apply() asked for (Qt 6.8+), not the system's.
    if (QGuiApplication::instance()) {
        switch (QGuiApplication::styleHints()->colorScheme()) {
        case Qt::ColorScheme::Dark:
            return Scheme::Dark;
        case Qt::ColorScheme::Light:
            return Scheme::Light;
        default:
            break;
        }
    }
#ifdef Q_OS_WIN
    const QSettings reg(
        "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        QSettings::NativeFormat);
    const QVariant v = reg.value("AppsUseLightTheme");
    if (v.isValid())
        return v.toInt() == 0 ? Scheme::Dark : Scheme::Light;
#endif
    return Scheme::Light;
}

Scheme scheme()
{
    return g_applied ? *g_applied : choose().scheme;
}

bool modern()
{
    return g_applied ? g_appliedModern : choose().modern;
}

Colors colors(Scheme s)
{
    return s == Scheme::Dark ? dark::semantic : kLight;
}

QPalette darkPalette()
{
    using namespace dark;
    QPalette p;
    for (auto g : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        p.setColor(g, QPalette::Window, window);
        p.setColor(g, QPalette::WindowText, text);
        p.setColor(g, QPalette::Base, base);
        p.setColor(g, QPalette::AlternateBase, alternateBase);
        p.setColor(g, QPalette::ToolTipBase, tooltipBase);
        p.setColor(g, QPalette::ToolTipText, text);
        p.setColor(g, QPalette::PlaceholderText, semantic.muted);
        p.setColor(g, QPalette::Text, text);
        p.setColor(g, QPalette::Button, button);
        p.setColor(g, QPalette::ButtonText, text);
        p.setColor(g, QPalette::BrightText, brightText);
        p.setColor(g, QPalette::Light, light);
        p.setColor(g, QPalette::Midlight, midlight);
        p.setColor(g, QPalette::Mid, mid);
        p.setColor(g, QPalette::Dark, darkRole);
        p.setColor(g, QPalette::Shadow, shadow);
        p.setColor(g, QPalette::Highlight, highlight);
        p.setColor(g, QPalette::HighlightedText, Qt::white);
        p.setColor(g, QPalette::Link, link);
        p.setColor(g, QPalette::LinkVisited, linkVisited);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        p.setColor(g, QPalette::Accent, highlight);
#endif
    }
    const auto D = QPalette::Disabled;
    p.setColor(D, QPalette::WindowText, disabledText);
    p.setColor(D, QPalette::Text, disabledText);
    p.setColor(D, QPalette::ButtonText, disabledText);
    p.setColor(D, QPalette::PlaceholderText, QColor(0x5E, 0x63, 0x6A));
    p.setColor(D, QPalette::Button, disabledButton);
    p.setColor(D, QPalette::Base, disabledBase);
    p.setColor(D, QPalette::Highlight, QColor(0x3A, 0x3F, 0x45));
    p.setColor(D, QPalette::HighlightedText, QColor(0xA0, 0xA6, 0xAD));
    p.setColor(D, QPalette::Link, disabledText);
    // Fusion etches disabled menu text with Light, a ghost copy on a dark menu: no etch.
    p.setColor(D, QPalette::Light, Qt::transparent);
    p.setColor(D, QPalette::LinkVisited, disabledText);
    return p;
}

Tokens modernTokens(Scheme s)
{
    return s == Scheme::Dark ? darkTokens() : lightTokens();
}

QPalette modernPalette(Scheme s)
{
    const Tokens t = modernTokens(s);
    const bool light = s == Scheme::Light;
    QPalette p;
    for (auto g : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        p.setColor(g, QPalette::Window, t.window);
        p.setColor(g, QPalette::WindowText, t.text);
        p.setColor(g, QPalette::Base, t.surface);
        p.setColor(g, QPalette::AlternateBase, t.alternate);
        p.setColor(g, QPalette::ToolTipBase, t.raised);
        p.setColor(g, QPalette::ToolTipText, t.text);
        p.setColor(g, QPalette::PlaceholderText, t.textMuted);
        p.setColor(g, QPalette::Text, t.text);
        p.setColor(g, QPalette::Button, t.control);
        p.setColor(g, QPalette::ButtonText, t.text);
        p.setColor(g, QPalette::BrightText, t.semantic.error);
        p.setColor(g, QPalette::Light, light ? QColor(Qt::white) : t.controlHover);
        p.setColor(g, QPalette::Midlight, t.track);   // progress bar track (progresspanel.cpp)
        p.setColor(g, QPalette::Mid, t.borderStrong);
        p.setColor(g, QPalette::Dark, t.borderInput);
        p.setColor(g, QPalette::Shadow, light ? QColor(0x9A, 0xA1, 0xAA) : QColor(0x0B, 0x0C, 0x0D));
        p.setColor(g, QPalette::Highlight, t.selection);
        p.setColor(g, QPalette::HighlightedText, t.text);
        p.setColor(g, QPalette::Link, t.accentText);
        p.setColor(g, QPalette::LinkVisited, light ? QColor(0x6B, 0x3F, 0xA0) : QColor(0xC3, 0xA6, 0xF0));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        p.setColor(g, QPalette::Accent, t.accent);
#endif
    }
    p.setColor(QPalette::Inactive, QPalette::Highlight, t.selectionInactive);
    const auto D = QPalette::Disabled;
    p.setColor(D, QPalette::WindowText, t.textDisabled);
    p.setColor(D, QPalette::Text, t.textDisabled);
    p.setColor(D, QPalette::ButtonText, t.textDisabled);
    p.setColor(D, QPalette::PlaceholderText, t.textDisabled);
    p.setColor(D, QPalette::Button, t.controlDisabled);
    p.setColor(D, QPalette::Base, t.controlDisabled);
    p.setColor(D, QPalette::Highlight, t.selectionInactive);
    p.setColor(D, QPalette::HighlightedText, t.textDisabled);
    p.setColor(D, QPalette::Link, t.textDisabled);
    p.setColor(D, QPalette::LinkVisited, t.textDisabled);
    p.setColor(D, QPalette::Light, Qt::transparent);   // no etched disabled text
    return p;
}

QString styleSheet(bool modernLook, Scheme s)
{
    return modernLook ? modernSheet(s) : classicSheet(s);
}

void apply(QApplication &app)
{
    const Choice c = choose();
    const Scheme s = c.scheme;
    g_applied = s;
    g_appliedModern = c.modern;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Keeps the platform (title bars, native dialogs, system palette) in the chosen scheme
    // even if Windows is switched while the app runs; no-op on platforms without support.
    QGuiApplication::styleHints()->setColorScheme(s == Scheme::Dark ? Qt::ColorScheme::Dark
                                                                     : Qt::ColorScheme::Light);
#endif
    if (c.modern) {
        const Tokens t = modernTokens(s);
        detail::current = t.semantic;
        const QPalette pal = modernPalette(s);
        auto *style = new ModernStyle(t);
        style->setPaletteCopy(pal);
        app.setStyle(style);
        app.setPalette(pal);
        QToolTip::setPalette(pal);
        // Windows 11's UI font where it exists; the size stays the system's.
        const QStringList fams = QFontDatabase::families();
        if (fams.contains("Segoe UI Variable Text")) {
            QFont f = QApplication::font();
            f.setFamilies({"Segoe UI Variable Text", "Segoe UI"});
            QApplication::setFont(f);
        }
        writeIcons(t);
        app.setStyleSheet(modernSheet(s));
        return;
    }
    detail::current = colors(s);
    if (s == Scheme::Dark) {
        // windowsvista ignores much of QPalette (native theme parts); Fusion draws from it.
        // The light look keeps the platform style and palette.
        app.setStyle(QStyleFactory::create("Fusion"));
        const QPalette pal = darkPalette();
        app.setPalette(pal);
        QToolTip::setPalette(pal);
    }
    app.setStyleSheet(classicSheet(s));
}

namespace {

// The app icon: a folder (with a down-arrow from 20 px) above a drive with an activity light -
// "a copy of my folders onto a drive". Flat shapes on the pixel grid, two colours plus white.
// Edges in whole pixels; hand-tuned at 16-32 px, the 32 px design scaled above that.
// Busy (tray during a sync): the activity light turns amber and twice as wide.
struct IconGeometry
{
    int dx0, dy0, dx1, dy1, dr;            // drive
    int fx0, fy0, fx1, fy1, tw, th, fr;    // folder body, tab width and height, radius
    int lx, ly, ld;                        // activity light: top left, side
    int sw, sy, hy, hw;                    // arrow (sw 0: none): shaft width, shaft top,
                                           // head top, head width (45 deg sides)
};

// At 20 and 24 the folder is an odd number of pixels wide, so the arrow (odd widths) ends in
// a single-pixel tip; the half pixel it sits right of the drive's centre balances the tab.
constexpr IconGeometry kIcon16{1, 11, 15, 15, 1, 2, 3, 14, 9, 5, 2, 1, 11, 12, 2, 0, 0, 0, 0};
constexpr IconGeometry kIcon20{1, 15, 19, 19, 1, 3, 4, 18, 13, 6, 2, 1, 14, 16, 2, 3, 5, 8, 7};
constexpr IconGeometry kIcon24{1, 17, 23, 22, 2, 4, 5, 21, 15, 6, 2, 1, 17, 18, 3, 3, 7, 10, 7};
constexpr IconGeometry kIcon32{2, 22, 30, 29, 2, 5, 6, 27, 20, 8, 3, 2, 23, 24, 3, 4, 8, 12, 10};

IconGeometry iconGeometry(int s)
{
    switch (s) {
    case 16: return kIcon16;
    case 20: return kIcon20;
    case 24: return kIcon24;
    case 32: return kIcon32;
    default: break;
    }
    const auto k = [s](int v) { return int(std::lround(v * s / 32.0)); };
    const IconGeometry &g = kIcon32;
    return {k(g.dx0), k(g.dy0), k(g.dx1), k(g.dy1), k(g.dr),
            k(g.fx0), k(g.fy0), k(g.fx1), k(g.fy1), k(g.tw), k(g.th), k(g.fr),
            k(g.lx), k(g.ly), k(g.ld),
            k(g.sw), k(g.sy), k(g.hy), k(g.hw)};
}

QRectF edges(int x0, int y0, int x1, int y1)
{
    return QRectF(QPointF(x0, y0), QPointF(x1, y1));
}

QImage drawAppIcon(int s, bool busy)
{
    const QColor blue(0x25, 0x63, 0xEB);
    const QColor slate(0x64, 0x74, 0x8B);
    const QColor amber(0xF5, 0x9E, 0x0B);
    const IconGeometry g = iconGeometry(s);
    QImage img(s, s, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    // drive
    p.setBrush(slate);
    p.drawRoundedRect(edges(g.dx0, g.dy0, g.dx1, g.dy1), g.dr, g.dr);
    p.setBrush(busy ? amber : QColor(Qt::white));
    p.drawRect(edges(busy ? g.lx - g.ld : g.lx, g.ly, g.lx + g.ld, g.ly + g.ld));
    // folder: body and tab (a 45 degree slope on its right where it is 3 px or taller)
    QPainterPath folder;
    folder.addRoundedRect(edges(g.fx0, g.fy0, g.fx1, g.fy1), g.fr, g.fr);
    const int slope = g.th >= 3 ? g.th : 0;
    QPainterPath tab;
    tab.addRoundedRect(edges(g.fx0, g.fy0 - g.th, g.fx0 + g.tw - slope, g.fy0 + g.fr), g.fr,
                       g.fr);
    folder = folder.united(tab);
    if (slope > 0) {
        const qreal x = g.fx0 + g.tw - slope;
        QPainterPath wedge;
        wedge.addPolygon(QPolygonF{{x - g.fr, qreal(g.fy0 - g.th)}, {x, qreal(g.fy0 - g.th)},
                                   {x + slope, qreal(g.fy0)}, {x + slope, qreal(g.fy0 + g.fr)},
                                   {x - g.fr, qreal(g.fy0 + g.fr)}});
        wedge.closeSubpath();
        folder = folder.united(wedge);
    }
    p.setBrush(blue);
    p.drawPath(folder);
    // arrow: shaft and head; below 40 px the head is a staircase of whole pixel rows
    if (g.sw > 0) {
        const qreal cx = (g.fx0 + g.fx1) / 2.0, w = g.sw / 2.0, h = g.hw / 2.0;
        p.setBrush(Qt::white);
        p.drawRect(QRectF(QPointF(cx - w, g.sy), QPointF(cx + w, g.hy)));
        if (s < 40) {
            for (int i = 0; 2 * i < g.hw; ++i)
                p.drawRect(QRectF(QPointF(cx - h + i, g.hy + i), QPointF(cx + h - i, g.hy + i + 1)));
        } else {
            p.drawPolygon(QPolygonF{{cx - h, qreal(g.hy)}, {cx + h, qreal(g.hy)}, {cx, g.hy + h}});
        }
    }
    p.end();
    return img;
}

} // namespace

QIcon appIcon(bool busy)
{
    // The same picture as resources/LocalStorage.ico (tests/icon writes it from this code);
    // its own colours in both schemes.
    QIcon icon;
    for (int s : {16, 20, 24, 32, 40, 48, 64, 128, 256})
        icon.addPixmap(QPixmap::fromImage(drawAppIcon(s, busy)));
    return icon;
}

} // namespace theme
