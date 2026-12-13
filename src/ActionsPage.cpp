#include "ActionsPage.h"

#include "Pet.h"
#include "behaviour/ActionSemantics.h"

#include <FluFlowLayout.h>
#include <FluRadioButton.h>
#include <FluVScrollView.h>

#include <QButtonGroup>
#include <QFontMetrics>
#include <QLabel>
#include <QShowEvent>
#include <QVBoxLayout>

ActionsPage::ActionsPage(Pet* pet, QWidget* parent) : QWidget(parent), pet_(pet)
{
    setObjectName(QStringLiteral("actionsPage"));
    // Without this a plain QWidget silently ignores the QSS background colour.
    setAttribute(Qt::WA_StyledBackground, true);

    scroll_ = new FluVScrollView(this);
    scroll_->setObjectName(QStringLiteral("actionsScroll"));

    // No page chrome (2026-12-14): the title and the hint line are gone, the radio
    // cards start right away. The category headers carry the manifest's own names.
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(35, 35, 35, 35);
    root->setSpacing(8);
    root->addWidget(scroll_, 1);

    auto* column = scroll_->getMainLayout();
    column->setContentsMargins(12, 12, 12, 12);
    // Card-to-card gap: the cards carry their own border, so the gap only has to
    // separate them -- bigger than the old 14 px, which flat sections needed to keep
    // a bold line of text from reading as part of the previous row.
    column->setSpacing(16);

    // One card per category, in table order: behaviour/ActionSemantics.h is generated
    // from the manifest and keeps a category's rows together, so a change of the
    // category string is the only split rule needed. The card gives the section a
    // visible boundary -- the flat flow this replaced was one undifferentiated wall
    // of names with only a 6 px gap and a bold line of text as separation. The header
    // text is the category verbatim (manifest data, not tr()).
    //
    // A radio's parent ends up being its card, so QRadioButton's default
    // autoExclusive-by-parent no longer spans the page: group_ keeps "exactly one
    // checked" across all 106.
    group_ = new QButtonGroup(this);

    // Uniform radio width: the widest manifest name plus the indicator and slack, so
    // every column edge lines up instead of following the ragged text widths. The
    // page font at construction time is the application default (the qss sets no font
    // for this page), same caveat the old tile had -- the slack covers it. Keeping
    // the flow layout (rather than a fixed-column grid) means the column count still
    // adapts when the window is wider.
    int maxNameWidth = 0;
    const QFontMetrics fm = fontMetrics();
    for (const semantics::Action& action : semantics::kActions) {
        maxNameWidth = qMax(maxNameWidth, fm.horizontalAdvance(QString::fromUtf8(action.name)));
    }
    const int radioWidth = maxNameWidth + 56;

    QString shown;
    QWidget* card = nullptr;
    FluFlowLayout* row = nullptr;
    for (const semantics::Action& action : semantics::kActions) {
        const QString category = QString::fromUtf8(action.category);
        if (category != shown) {
            shown = category;

            card = new QWidget(this);
            card->setObjectName(QStringLiteral("categoryCard"));
            // Without this a plain QWidget silently ignores the QSS background colour.
            card->setAttribute(Qt::WA_StyledBackground, true);
            auto* cardLayout = new QVBoxLayout(card);
            cardLayout->setContentsMargins(16, 12, 16, 12);
            cardLayout->setSpacing(8);

            auto* header = new QLabel(category);
            header->setObjectName(QStringLiteral("categoryHeader"));
            cardLayout->addWidget(header);

            row = new FluFlowLayout(0, 12, 8);
            cardLayout->addLayout(row);
            column->addWidget(card);
        }

        const QString file = QString::fromUtf8(action.file);
        auto* radio = new FluRadioButton(QString::fromUtf8(action.name), this);
        radio->setFixedWidth(radioWidth);
        // clicked(), never toggled(): refreshCurrent() writes checked directly (a
        // mirror write must not feed back into playAction). The click checks the radio
        // right away through the group and Pet::playAction() -- the same
        // switchAction() path the tray menu uses -- only confirms it with
        // baseActionChanged once the sheet is decoded and on the stage.
        connect(radio, &QRadioButton::clicked, this, [this, file]() {
            if (pet_) {
                pet_->playAction(file);
            }
        });
        group_->addButton(radio);
        radios_.insert(file, radio);
        row->addWidget(radio);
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
    // Nothing to translate: the page chrome (title + hint line) was removed on
    // 2026-12-14 and the 106 radio labels and the category headers are asset-manifest
    // data, deliberately left alone -- the pack ships Chinese action names and the app
    // has no translation of its own for them. The hook stays because AiGirls calls it.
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
    for (auto it = radios_.cbegin(); it != radios_.cend(); ++it) {
        // The native checked state is the whole highlight. setChecked() does not emit
        // clicked, so this mirror write never reaches playAction(); the group's
        // exclusivity clears the previous card's radio in the same pass.
        it.value()->setChecked(it.key() == current);
    }
}
