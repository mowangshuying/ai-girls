#include "RolePage.h"

#include "Pet.h"
#include "behaviour/Affinity.h"
#include "behaviour/ScrollScale.h"

#include <FluCheckBox.h>
#include <FluRadioButton.h>
#include <FluLabel.h>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

RolePage::RolePage(Pet* pet, QWidget* parent) : QWidget(parent), pet_(pet)
{
    // Same card treatment as the other content pages (AiGirls.qss #rolePage);
    // without WA_StyledBackground a plain QWidget silently ignores the qss.
    setObjectName(QStringLiteral("rolePage"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(35, 35, 35, 35);
    root->setSpacing(12);

    hintLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    hintLabel_->setObjectName(QStringLiteral("roleHint"));
    root->addWidget(hintLabel_);

    // The ladder is Pet's constant table (also behind the tray size submenu and
    // the wheel); mirroring it here costs nothing and keeps one source of truth.
    // Buttons sit in one horizontal row (user feedback): same parent widget, so
    // Qt's default radio exclusivity still applies without a QButtonGroup.
    scales_ = pet_ ? pet_->sizeValues() : QVector<qreal>();
    auto* row = new QHBoxLayout;
    row->setSpacing(18);
    for (int i = 0; i < scales_.size(); ++i) {
        auto* button = new FluRadioButton(QStringLiteral("%1%").arg(int(qRound(scales_.at(i) * 100.0))), this);
        // clicked(), not toggled(): setChecked() from the change signal must not
        // feed back into setDisplayScale(). Same-parent radio buttons are
        // exclusive by Qt's default, one per ladder rung.
        connect(button, &QRadioButton::clicked, this, [this, i] { pet_->setDisplayScale(scales_.at(i)); });
        row->addWidget(button);
        scaleButtons_.append(button);
    }

    row->addStretch();
    root->addLayout(row);
    root->addSpacing(24);

    // Section title for the two window-behavior toggles below, mirroring the
    // size hint above (same FluLabel style and sentence form).
    sectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    sectionLabel_->setObjectName(QStringLiteral("roleSection"));
    root->addWidget(sectionLabel_);

    // Click-through toggle: the same preference as the tray toggle
    // (isClickThroughRequested()), the same setClickThrough() path -- the
    // grace window and the exception suspensions live in Pet, this page
    // only mirrors the preference.
    clickThroughCheck_ = new FluCheckBox(tr("点击穿透"), this);
    root->addWidget(clickThroughCheck_);
    root->addSpacing(24);
    // Section title for the always-on-top toggle (same FluLabel style).
    topmostLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    topmostLabel_->setObjectName(QStringLiteral("roleSection"));
    root->addWidget(topmostLabel_);

    // Always-on-top: the same preference as the tray toggle (isTopmost());
    // rebuildWindowFlags()'s native-handle recreation and the bubble z-band
    // sync live in Pet, this page only mirrors the preference.
    topmostCheck_ = new FluCheckBox(tr("始终置顶"), this);
    root->addWidget(topmostCheck_);
    root->addSpacing(24);
    // §10.7 affinity group: the same section-title + checkbox shape as the two
    // groups above, plus a read-only value line. The score is Pet-owned (gestures
    // and the daily settle write it); this page only mirrors it through
    // Pet::affinityChanged(), exactly like every other control here.
    affinityLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    affinityLabel_->setObjectName(QStringLiteral("roleSection"));
    root->addWidget(affinityLabel_);
    affinityCheck_ = new FluCheckBox(tr("好感度"), this);
    root->addWidget(affinityCheck_);
    affinityValue_ = new FluLabel(FluLabelStyle::BodyTextBlockStyle, this);
    root->addWidget(affinityValue_);
    root->addStretch();

    if (pet_) {
        reflectScale(pet_->displayScale());
        connect(pet_, &Pet::displayScaleChanged, this, &RolePage::reflectScale);
        clickThroughCheck_->setChecked(pet_->isClickThroughRequested());
        connect(pet_, &Pet::clickThroughChanged, this,
                [this](bool on) { clickThroughCheck_->setChecked(on); });
        topmostCheck_->setChecked(pet_->isTopmost());
        connect(pet_, &Pet::topmostChanged, this,
                [this](bool on) { topmostCheck_->setChecked(on); });
        // The other half of the pair, and the half these two checkboxes were shipped
        // without: a box that only ever reflects a preference is not a control.
        // clicked(), not checkState/toggled -- the two lines above write the box with
        // setChecked(), and only a real click may write back to Pet, or the mirror and
        // the request would chase each other around the ring. Pet stays the one truth
        // source: it persists the value, rebuilds the flags and echoes the result back
        // through the change signals, so a refusal simply snaps the box back.
        connect(clickThroughCheck_, &QCheckBox::clicked, this,
                [this](bool on) { pet_->setClickThrough(on); });
        connect(topmostCheck_, &QCheckBox::clicked, this,
                [this](bool on) { pet_->setTopmost(on); });
        // The checkbox mirrors first, then writes back on a real click only --
        // the same contract as the two toggles above: setChecked() driven by the
        // change signal must never feed back into the setter, or the mirror and
        // the request chase each other around the ring. Pet stays the one truth
        // source: it persists pet/affinityEnabled, applies withEnabled() and
        // echoes the result through affinityChanged(); a refusal just snaps the
        // box back.
        affinityCheck_->setChecked(pet_->isAffinityEnabled());
        connect(pet_, &Pet::affinityChanged, this, &RolePage::reflectAffinity);
        connect(affinityCheck_, &QCheckBox::clicked, this,
                [this](bool on) { pet_->setAffinityEnabled(on); });
        reflectAffinity();
    }

    retranslateUi();
}

void RolePage::retranslateUi()
{
    hintLabel_->setText(tr("选择桌宠的显示大小。"));
    sectionLabel_->setText(tr("开启后，点击会穿过她落到桌面。"));
    clickThroughCheck_->setText(tr("点击穿透"));
    topmostLabel_->setText(tr("开启后，她始终浮在其它窗口之上。"));
    topmostCheck_->setText(tr("始终置顶"));
    affinityLabel_->setText(tr("开启后，日常互动会攒亲近值，几天不理她会慢慢回落。"));
    affinityCheck_->setText(tr("好感度"));
    // The value line carries tr() fragments, and the score may have moved while
    // the language was switching, so it re-renders through the same mirror.
    reflectAffinity();
}

void RolePage::reflectScale(qreal scale)
{
    if (!pet_) {
        return;
    }
    const int rung = scrollscale::nearestRung(pet_->sizeValues(), scale);
    for (int i = 0; i < scaleButtons_.size(); ++i) {
        scaleButtons_.at(i)->setChecked(i == rung);
    }
}

void RolePage::reflectAffinity()
{
    if (!pet_) {
        return;
    }
    // While the switch is off the score is frozen, not reset: the line says so
    // instead of hiding it, and the number shown is the kept value (the idle
    // draw reads the neutral middle internally, that is Pet's business).
    const int score = pet_->affinityScore();
    if (pet_->isAffinityEnabled()) {
        affinityValue_->setText(tr("当前好感度：%1 / %2").arg(score).arg(affinity::kMax));
    } else {
        affinityValue_->setText(tr("已关闭（分数保持在 %1）。").arg(score));
    }
}
