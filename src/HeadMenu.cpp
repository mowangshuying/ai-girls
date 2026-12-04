#include "HeadMenu.h"

#include <QColor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>

#include "FluDef.h"
#include "FluIconUtils.h"

namespace {

constexpr int kButtonDiameter = 44;
constexpr int kGlyphPixel = 22;

// Dark disc + light ring, matching the mock the user supplied. The glyph comes
// from the same Fluent icon font the menu uses, drawn near-white because the
// disc is dark; the radius is half the diameter so the button stays a circle.
QPushButton* roundButton(FluAwesomeType glyph, const QString& tip)
{
    QPushButton* button = new QPushButton;
    button->setFixedSize(kButtonDiameter, kButtonDiameter);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tip);
    button->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(glyph, QColor(240, 240, 240), kGlyphPixel, kGlyphPixel)));
    button->setIconSize(QSize(kGlyphPixel, kGlyphPixel));
    button->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: #1c1c1c; border: 2px solid #d0d0d0; border-radius: 22px; }"
        "QPushButton:hover { background-color: #333333; }"
        "QPushButton:pressed { background-color: #454545; }"));
    return button;
}

} // namespace

HeadMenu::HeadMenu(QWidget* pet)
    : QWidget(pet, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), pet_(pet)
{
    setAttribute(Qt::WA_TranslucentBackground, true);

    chat_ = roundButton(FluAwesomeType::Message, QStringLiteral("对话"));
    settings_ = roundButton(FluAwesomeType::Settings, QStringLiteral("设置"));
    quit_ = roundButton(FluAwesomeType::PowerButton, QStringLiteral("退出"));

    QHBoxLayout* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(14);
    row->addWidget(chat_);
    row->addWidget(settings_);
    row->addWidget(quit_);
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
