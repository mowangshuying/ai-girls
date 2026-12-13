#include "ActionsPage.h"

#include "Pet.h"
#include "behaviour/ActionSemantics.h"

#include <FluFlowLayout.h>
#include <FluRadioButton.h>
#include <FluVScrollView.h>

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
    // sections start right away. The category headers carry the manifest's own names.
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(35, 35, 35, 35);
    root->setSpacing(8);
    root->addWidget(scroll_, 1);

    auto* column = scroll_->getMainLayout();
    column->setContentsMargins(12, 12, 12, 12);
    column->setSpacing(14);

    // One section per category, in table order: behaviour/ActionSemantics.h is
    // generated from the manifest and keeps a category's rows together, so a change
    // of the category string is the only split rule needed. The header text is the
    // category verbatim (manifest data, not tr()).
    //
    // The radios flow horizontally inside the category (12 px between names, 8 px
    // between wrapped rows) and every one of them shares the scroll view's single
    // content widget as its parent, which is what makes QRadioButton's default
    // autoExclusive keep exactly one checked across all 106 -- no QButtonGroup.
    QString shown;
    FluFlowLayout* row = nullptr;
    for (const semantics::Action& action : semantics::kActions) {
        const QString category = QString::fromUtf8(action.category);
        if (category != shown) {
            shown = category;

            auto* header = new QLabel(category);
            header->setObjectName(QStringLiteral("categoryHeader"));
            // The header belongs to the row it introduces, and a section must not be
            // split across that gap, so the spacing before it is tightened: the column's
            // own 14 px would otherwise read as belonging to the previous flow.
            column->addSpacing(6);
            column->addWidget(header);

            row = new FluFlowLayout(0, 12, 8);
            column->addLayout(row);
        }

        const QString file = QString::fromUtf8(action.file);
        // The label is the full manifest name: a radio row sizes to its content, so the
        // 96x96 tile's hand-rolled glyph wrapping is gone for good.
        auto* radio = new FluRadioButton(QString::fromUtf8(action.name), this);
        // clicked(), never toggled(): refreshCurrent() writes checked directly (a
        // mirror write must not feed back into playAction). The click checks the radio
        // right away through autoExclusive and Pet::playAction() -- the same switchAction()
        // path the tray menu uses -- only confirms it with baseActionChanged once the
        // sheet is decoded and on the stage.
        connect(radio, &QRadioButton::clicked, this, [this, file]() {
            if (pet_) {
                pet_->playAction(file);
            }
        });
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
        // The native checked state replaces the tile's dynamic "current" property:
        // setChecked() is the whole highlight, no polish() round-trip needed. It does
        // not emit clicked, so this mirror write never reaches playAction().
        it.value()->setChecked(it.key() == current);
    }
}
