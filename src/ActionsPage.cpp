#include "ActionsPage.h"

#include "Pet.h"
#include "behaviour/ActionSemantics.h"

#include <FluFlowLayout.h>
#include <FluVScrollView.h>

#include <QLabel>
#include <QFontMetrics>
#include <QPushButton>
#include <QShowEvent>
#include <QStyle>
#include <QVBoxLayout>

namespace {
// Square size and the grid gaps. Both are geometry, not palette, so they live here
// instead of in the stylesheets (the repo keeps colours out of C++). Declared before
// ActionTile because the inline constructor body already uses them.
constexpr int kTileSize = 96;
constexpr int kTileSpacing = 8;
// Must agree with QPushButton#actionTile in stylesheet/<theme>/AiGirls.qss: 12px glyph
// size, and 96 less the 1px border and the 4px padding on both sides, minus slack for a
// trailing glyph. Only the label geometry is repeated here -- colours stay in the qss.
constexpr int kTileFontPixelSize = 12;
constexpr int kTileTextWidth = 84;

// One square per action. A QPushButton rather than a bare QWidget: clicked(),
// keyboard activation and the :hover/:pressed pseudo-states come for free, and a
// button honours a QSS background without WA_StyledBackground. file_ is the manifest
// file name (with the .webp suffix) -- the exact string Pet::switchAction() matches
// and the key the highlight pass looks up.
class ActionTile : public QPushButton
{
public:
    ActionTile(const QString& name, const QString& file, QWidget* parent = nullptr)
        : QPushButton(QString(), parent), file_(file)
    {
        setObjectName(QStringLiteral("actionTile"));
        setFixedSize(kTileSize, kTileSize);
        // The manifest names are up to a dozen Chinese characters, so the label has to
        // break inside the square instead of being elided. Qt 6.9 offers no knob for
        // this: QPushButton has no word-wrap (QAbstractButton and QToolButton headers
        // both lack it) and no setAlignment() either. Breaking the text here is also
        // what the qss text-align: center then centres -- one wrapped block, not a
        // single clipped line.
        setText(wrapLabel(name));
        setCursor(Qt::PointingHandCursor);
        // Spoken by assistive tech; the visible text is the same string.
        setAccessibleName(name);
        // Full name on hover, in case the wrapped label reads awkwardly.
        setToolTip(name);
    }

    const QString& file() const { return file_; }

private:
    // Greedy per-character break: Chinese action names have no word boundaries, so the
    // only sane unit is the glyph. Measured against the box the stylesheet paints
    // (96 less the 1px border and the 4px padding, with a glyph of slack) using the same
    // pixel size the stylesheet sets -- the widget's own font is still the application
    // default at this point, so it cannot be trusted for metrics.
    static QString wrapLabel(const QString& name)
    {
        QFont font;
        font.setPixelSize(kTileFontPixelSize);
        const QFontMetrics metrics(font);

        QString wrapped;
        int used = 0;
        for (const QChar& glyph : name) {
            const int width = metrics.horizontalAdvance(glyph);
            if (!wrapped.isEmpty() && wrapped.back() != QLatin1Char('\n')
                && used + width > kTileTextWidth) {
                wrapped += QLatin1Char('\n');
                used = 0;
            }
            wrapped += glyph;
            used += width;
        }
        return wrapped;
    }

    QString file_;
};
} // namespace

ActionsPage::ActionsPage(Pet* pet, QWidget* parent) : QWidget(parent), pet_(pet)
{
    setObjectName(QStringLiteral("actionsPage"));
    // Without this a plain QWidget silently ignores the QSS background colour.
    setAttribute(Qt::WA_StyledBackground, true);

    scroll_ = new FluVScrollView(this);
    scroll_->setObjectName(QStringLiteral("actionsScroll"));

    titleLabel_ = new QLabel(this);
    titleLabel_->setObjectName(QStringLiteral("actionsTitle"));
    hintLabel_ = new QLabel(this);
    hintLabel_->setObjectName(QStringLiteral("actionsHint"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(35, 35, 35, 35);
    root->setSpacing(8);
    root->addWidget(titleLabel_);
    root->addWidget(hintLabel_);
    root->addWidget(scroll_, 1);

    auto* column = scroll_->getMainLayout();
    column->setContentsMargins(12, 12, 12, 12);
    column->setSpacing(14);

    // One section per category, in table order: behaviour/ActionSemantics.h is
    // generated from the manifest and keeps a category's rows together, so a change
    // of the category string is the only split rule needed. The header text is the
    // category verbatim (manifest data, not tr()).
    QString shown;
    FluFlowLayout* grid = nullptr;
    for (const semantics::Action& action : semantics::kActions) {
        const QString category = QString::fromUtf8(action.category);
        if (category != shown) {
            shown = category;

            auto* header = new QLabel(category);
            header->setObjectName(QStringLiteral("categoryHeader"));
            // The header belongs to the grid it introduces, and a section must not be
            // split across that gap, so the spacing before it is tightened: the column's
            // own 14 px would otherwise read as belonging to the previous grid.
            column->addSpacing(6);
            column->addWidget(header);

            // margin 0: the column already provides the 12 px inset; spacing 8 keeps the
            // squares apart in both axes.
            grid = new FluFlowLayout(0, kTileSpacing, kTileSpacing);
            column->addLayout(grid);
        }

        const QString file = QString::fromUtf8(action.file);
        auto* tile = new ActionTile(QString::fromUtf8(action.name), file);
        // The file is captured by value: it outlives the loop, and the tile keeps its
        // own copy for the highlight pass anyway.
        connect(tile, &QPushButton::clicked, this, [this, file]() {
            if (pet_) {
                pet_->playAction(file);
            }
        });
        tiles_.insert(file, tile);
        grid->addWidget(tile);
    }
    column->addStretch(1);

    retranslateUi();

    // The base action also moves when the pet itself decides (an override handed back
    // is not a base change, so only setSheet() emits). Emitted from the pet, which
    // outlives this page.
    if (pet_) {
        connect(pet_, &Pet::baseActionChanged, this, [this](const QString&) {
            refreshCurrent();
        });
    }
}

void ActionsPage::retranslateUi()
{
    // Only the chrome. The 106 tile labels and the category headers are asset-manifest
    // data and are deliberately left alone: the pack ships Chinese action names and the
    // app has no translation of its own for them.
    titleLabel_->setText(tr("动作库"));
    hintLabel_->setText(tr("点击方块即可播放该动作。"));
}

void ActionsPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // Covers the case the signal cannot: the tray menu or the head buttons changed the
    // base action while this page was hidden.
    refreshCurrent();
}

void ActionsPage::refreshCurrent()
{
    if (!pet_) {
        return;
    }
    const QString current = pet_->currentActionFile();
    for (auto it = tiles_.cbegin(); it != tiles_.cend(); ++it) {
        QWidget* tile = it.value();
        // The dynamic property is what the [current="true"] selector matches. Setting it
        // is not enough on its own -- the style has to re-resolve the rules for this
        // widget, which is what polish() forces (the repo's setProperty + polish pattern,
        // see AGENTS.md FluentUI conventions).
        tile->setProperty("current", it.key() == current);
        tile->style()->polish(tile);
    }
}
