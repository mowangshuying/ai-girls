#include "HeadMenu.h"

#include "Pet.h"

#include <QGuiApplication>
#include <QIcon>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>

#include "FluIconUtils.h"
#include "FluStyleSheetUtils.h"
#include "FluThemeUtils.h"

namespace {

// 80% of the first shipped size (user verdict 2026-12-09), glyph scaled with it.
constexpr int kButtonDiameter = 35;
constexpr int kGlyphPixel = 18;

// Gap between a disc and the character's own box.
constexpr int kBodyGap = 8;

// The object name is the whole styling contract: stylesheet/<theme>/HeadMenu.qss
// matches QPushButton#headMenuButton and owns the disc fill, ring and radius.
// Deliberately no setStyleSheet here -- a colour baked into this TU would pin the
// buttons to one theme and silently win over the QSS.
// The parent is not optional bookkeeping: this widget has no layout, so nothing
// would adopt these buttons later. Parentless push buttons are top-level windows --
// they leave the popup's grab() empty and stop following it.
QPushButton* roundButton(const QString& tip, QWidget* parent)
{
    QPushButton* button = new QPushButton(parent);
    button->setObjectName(QStringLiteral("headMenuButton"));
    button->setFixedSize(kButtonDiameter, kButtonDiameter);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tip);
    button->setIconSize(QSize(kGlyphPixel, kGlyphPixel));
    return button;
}

} // namespace

HeadMenu::HeadMenu(Pet* pet)
    : QWidget(pet, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), pet_(pet)
{
    setAttribute(Qt::WA_TranslucentBackground, true);

    // No layout on purpose. The three discs sit against the character's own opaque
    // box, which only changes when she moves, scales or switches action; a layout
    // would have to model the hole she stands in as a spacer column whose width has
    // to be recomputed at popup time anyway. arrange() sets three rects directly.
    chat_ = roundButton(QStringLiteral("对话"), this);
    settings_ = roundButton(QStringLiteral("设置"), this);
    quit_ = roundButton(QStringLiteral("退出"), this);

    applyTheme();
    // The pet is not in the main window's widget tree, so AiGirls's own
    // onThemeChanged() never reaches these buttons -- subscribe directly, the same
    // single source of truth the title-bar button and the Settings combo use.
    connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this, [this](FluTheme) { applyTheme(); });
}

void HeadMenu::applyTheme()
{
    const FluTheme theme = FluThemeUtils::getUtils()->getTheme();

    // getFluentIconPixmap(type, theme, w, h) picks the pen colour FluentUI uses
    // for controls in that theme, so the glyph flips to dark on the light discs.
    chat_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(chatGlyph_, theme, kGlyphPixel, kGlyphPixel)));
    settings_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(settingsGlyph_, theme, kGlyphPixel, kGlyphPixel)));
    quit_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(quitGlyph_, theme, kGlyphPixel, kGlyphPixel)));

    // The theme argument is not what picks the file: this overload assembles
    // <styleSheetDir>/<currentTheme>/<fileName> from FluThemeUtils, which is the
    // same assembly AiGirls::onThemeChanged() relies on.
    FluStyleSheetUtils::setQssByFileName(QStringLiteral("HeadMenu.qss"), this, theme);
}

void HeadMenu::arrange()
{
    // Her own box, not the sprite window: the frame is 16:9 and the character only
    // occupies its opaque bounding box, so the window edge is a wide band of
    // transparent padding away from her side and below her feet.
    const QRect visible = pet_->visibleSpriteRect();
    const QRect body(pet_->mapToGlobal(visible.topLeft()), visible.size());

    const int d = kButtonDiameter;
    const int half = d / 2;

    // 对话 and 设置 flank her at the body's lower quarter -- moved down from the
    // vertical midline per user feedback (they used to hover beside her head),
    // 退出 sits centred under her feet. The triangle is defined by HER box rather
    // than by a fixed grid: the base spans body width + 2 gaps, so the shape stays
    // even as she is scaled or switches action -- and the destructive control keeps
    // the isolated downward apex.
    const int flankY = body.top() + body.height() * 3 / 4 - half;
    const QRect left(QPoint(body.left() - kBodyGap - d, flankY), QSize(d, d));
    const QRect right(QPoint(body.right() + kBodyGap, flankY), QSize(d, d));
    const QRect below(QPoint(body.center().x() - half, body.bottom() + kBodyGap), QSize(d, d));

    const QRect bound = left.united(right).united(below);
    const QPoint origin = bound.topLeft();
    setGeometry(bound);
    chat_->setGeometry(left.translated(-origin));
    settings_->setGeometry(right.translated(-origin));
    quit_->setGeometry(below.translated(-origin));
}

void HeadMenu::popUp()
{
    arrange();

    QScreen* screen = QGuiApplication::screenAt(pet_->frameGeometry().center());
    if (screen) {
        const QRect available = screen->availableGeometry();
        // A pet parked against an edge slides the whole triangle back onto the work
        // area. It may then overlap her -- better than discs nobody can reach.
        QPoint pos = geometry().topLeft();
        pos.setX(qBound(available.left(), pos.x(),
                       qMax(available.left(), available.right() - geometry().width())));
        pos.setY(qBound(available.top(), pos.y(),
                       qMax(available.top(), available.bottom() - geometry().height())));
        move(pos);
    }
    show();
}

// A press anywhere in this window that is not a disc dismisses the menu. Without it
// the transparent middle -- the space she is standing in -- would swallow the click:
// Qt only auto-dismisses a popup for presses OUTSIDE its window rect, and that rect
// now spans the whole triangle.
void HeadMenu::mousePressEvent(QMouseEvent* event)
{
    Q_UNUSED(event)
    hide();
}
