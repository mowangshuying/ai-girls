#include "HeadMenu.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QPushButton>
#include <QScreen>

#include "FluIconUtils.h"
#include "FluStyleSheetUtils.h"
#include "FluThemeUtils.h"

namespace {

constexpr int kButtonDiameter = 44;
constexpr int kGlyphPixel = 22;

// The object name is the whole styling contract: stylesheet/<theme>/HeadMenu.qss
// matches QPushButton#headMenuButton and owns the disc fill, ring and radius.
// Deliberately no setStyleSheet here -- a colour baked into this TU would pin the
// buttons to one theme and silently win over the QSS.
QPushButton* roundButton(const QString& tip)
{
    QPushButton* button = new QPushButton;
    button->setObjectName(QStringLiteral("headMenuButton"));
    button->setFixedSize(kButtonDiameter, kButtonDiameter);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tip);
    button->setIconSize(QSize(kGlyphPixel, kGlyphPixel));
    return button;
}

} // namespace

HeadMenu::HeadMenu(QWidget* pet)
    : QWidget(pet, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), pet_(pet)
{
    setAttribute(Qt::WA_TranslucentBackground, true);

    chat_ = roundButton(QStringLiteral("对话"));
    settings_ = roundButton(QStringLiteral("设置"));
    quit_ = roundButton(QStringLiteral("退出"));

    QHBoxLayout* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(14);
    row->addWidget(chat_);
    row->addWidget(settings_);
    row->addWidget(quit_);

    applyTheme();
    // The pet is not in the main window's widget tree, so AiGirlsGarden's own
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
    // same assembly AiGirlsGarden::onThemeChanged() relies on.
    FluStyleSheetUtils::setQssByFileName(QStringLiteral("HeadMenu.qss"), this, theme);
}

void HeadMenu::popUp()
{
    adjustSize();
    const QPoint petTopLeft = pet_->mapToGlobal(QPoint(0, 0));
    // The character's crown sits at ~10% of the frame height (the sprite bbox
    // starts at y=36 of 360); the sky above it is transparent, so the row can
    // float partly over the window edge and still read as "above the head".
    int x = petTopLeft.x() + pet_->width() / 2 - width() / 2;
    int y = petTopLeft.y() + static_cast<int>(pet_->height() * 0.10) - height() - 6;

    if (QScreen* screen = QGuiApplication::screenAt(pet_->frameGeometry().center())) {
        const QRect available = screen->availableGeometry();
        x = qBound(available.left(), x, available.right() - width());
        if (y < available.top()) {
            y = petTopLeft.y() + 6; // no sky left above: tuck under the top edge instead
        }
    }
    move(x, y);
    show();
}
