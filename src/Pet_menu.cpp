// Theme slice of the Pet class implementation: tray, menus and surfaces.
// Tray icon composition (trayIconFor), lazy surface assembly (ensureTray /
// ensureHeadMenu / ensureChatBubble / ensureMainWindow / presentMainWindow),
// the FluentUI action menu (ensureMenu / refreshChecks / playAction /
// switchAction / menuTreeText / contextMenuEvent) and the CLI capture probes,
// plus the menu-only anonymous helpers above them. Every line moved verbatim
// out of Pet.cpp, behaviour unchanged.

#include "Pet.h"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QContextMenuEvent>
#include <QEvent>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QTextStream>

#include "ActionLibrary.h"
#include "AiGirls.h"
#include "AppConfig.h"
#include "behaviour/ActionSemantics.h"
#include "FluAction.h"
#include "FluDef.h"
#include "FluIconUtils.h"
#include "FluPMenu.h"
#include "FluThemeUtils.h"
#include "HeadMenu.h"
#include "PetChatBubble.h"

// FluPMenuStyle draws no check indicator at all (its CE_MenuItem handler looks at
// neither checkState nor QAction::isChecked), so the active entry keeps being
// marked with a CheckMark glyph. The style only reserves the icon column once some
// action of that menu owns an icon (hasChildIcon()), so every entry starts with
// this transparent placeholder instead: marking an item then cannot shift the
// labels of its siblings.
QIcon markPlaceholder(const QSize& iconSize)
{
    QPixmap pixmap(iconSize);
    pixmap.fill(Qt::transparent);
    return QIcon(pixmap);
}

// Glyph ink height is a design property, not a pipeline one: every FluAction
// renders its glyph at 0.7 of the icon slot, but ChromeClose's X fills the em
// box (measured 14 px ink in the 20 px slot) while Pause / Pin / Zoom /
// MapLayers carry built-in padding (12 px), which made the quit row read as
// oversized. Re-render a glyph shrunk to the 12 px ink height and centred in
// the slot. The app has no runtime theme switch (no setTheme call in src/),
// so the one-off custom icon is not at risk of FluAction::onThemeChanged
// replacing it with the unbalanced 30 px render.
QIcon balancedGlyphIcon(FluAwesomeType type, int slot)
{
    const QPixmap glyph = FluIconUtils::getFluentIconPixmap(type, FluThemeUtils::getUtils()->getTheme(), slot, slot);
    const int ink = slot * 12 / 14; // 20 -> 17, X ink 14 -> 12
    QPixmap canvas(slot, slot);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawPixmap((slot - ink) / 2, (slot - ink) / 2, ink, ink, glyph);
    painter.end();
    return QIcon(canvas);
}

// Submenu row. QMenu::addMenu() would use the child's menuAction(), a plain
// QAction whose icon is frozen at whatever theme was active when it was built;
// attaching the child menu to a FluAction instead puts the row glyph on the same
// theme-refresh path as every other entry. QMenu treats an action with a menu
// attached as a submenu trigger, which is exactly what its own menuAction() is.
FluAction* submenuRow(QWidget* owner, FluPMenu* subMenu, const QString& title, FluAwesomeType icon)
{
    // The text-only ctor leaves the action without an icon; callers passing None
    // must pin the icon column themselves with a transparent placeholder (see
    // ensureMenu). An icon-less row keeps the menu's m_hasIcon false only until
    // the first child submenu lays out: that child's sizeFromContents travels up
    // the style proxy chain with the child as widget, flips this menu's m_hasIcon
    // mid-session, and the next repaint jumps every row's text by the icon column.
    FluAction* row = icon == FluAwesomeType::None ? new FluAction(title, owner)
                                                  : new FluAction(icon, title, owner);
    row->setMenu(subMenu);
    return row;
}

// Bounding box of the non-transparent pixels of an ARGB32_Premultiplied image
// (memory order B,G,R,A on little-endian), null when the image is empty. Used
// to trim the transparent padding of a 16:9 sheet frame down to the character
// itself -- the same rule scripts/make_icon.ps1 applies to the exe icon.
// Same floor the sheet loader uses (SpriteSheet's kOpaqueAlphaThreshold), and for the
// same measured reason: WebP carries lossy edge debris at alpha 1-7. Treating "not
// exactly zero" as opaque means one stray speck in the padding sets the box to the
// whole 16:9 frame, and the character is then scaled down to a sliver inside the
// 128 canvas -- the exact failure this crop exists to prevent, arriving silently.
constexpr uchar kOpaqueAlphaThreshold = 8;

QRect opaqueBoundingBox(const QImage& image)
{
    int minX = image.width(), minY = image.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < image.height(); ++y) {
        const uchar* line = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            if (line[x * 4 + 3] >= kOpaqueAlphaThreshold) {
                minX = qMin(minX, x);
                maxX = qMax(maxX, x);
                minY = qMin(minY, y);
                maxY = qMax(maxY, y);
            }
        }
    }
    if (maxX < minX || maxY < minY) {
        return QRect();
    }
    return QRect(minX, minY, maxX - minX + 1, maxY - minY + 1);
}

// Rows a single popup can show before it would leave the work area.
// FluPMenuStyle deliberately does not draw CE_MenuScroller, so an over-tall
// menu is not scrollable: the overflow is simply unreachable. A category that
// cannot fit is therefore split into sibling pages at build time.
// Row pitch is ppMenuItemHeight + ppMenuItemSpacing (30 + 2 in all three themes).
int menuRowBudget(const FluPMenu* menu)
{
    const int pitch = qMax(1, menu->getMenuItemHeight() + menu->getMenuItemSpacing());
    // The menu is built once, before any popup position is known, so the primary
    // screen is the only honest reference here. Two rows of slack cover the
    // cursor anchor and the panel border.
    const QScreen* screen = QGuiApplication::primaryScreen();
    const int available = screen ? screen->availableGeometry().height() : 1040;
    return qMax(4, (available - 2 * pitch) / pitch);
}

void setMenuMark(FluAction* item, bool active, const QIcon& placeholder)
{
    if ((item->getAwesomeType() == FluAwesomeType::CheckMark) == active) {
        return;
    }
    if (active) {
        item->setAwesomeType(FluAwesomeType::CheckMark);
    } else {
        // setAwesomeType(None) keeps the previous icon, so clear it by hand.
        item->setAwesomeType(FluAwesomeType::None);
        item->setIcon(placeholder);
    }
}

QIcon Pet::trayIconFor(const SpriteSheet& sheet)
{
    // The character is the icon: frameImage() already composites one frame onto a
    // transparent ARGB32_Premultiplied image, so no extra asset has to ship.
    // But the frames are 16:9: fitting one into a square canvas leaves the figure
    // a narrow band that the shell then shrinks to a few tray pixels. Crop to the
    // opaque bounding box first and re-centre it in a square with a small margin
    // — the same rule scripts/make_icon.ps1 applies to the exe icon.
    // 256 keeps the figure ~115 px tall from the 320x180 decoded frame, so the
    // 120 px canvas fill is a near 1:1 copy instead of a blurry upscale.
    const QImage frame = sheet.frameImage(0, QSize(256, 256));
    const QRect box = opaqueBoundingBox(frame);
    QImage canvas(128, 128, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    if (!box.isEmpty()) {
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        // ~6% margin so the figure does not touch the tray's rounded corners.
        const QSize fitted = box.size().scaled(QSize(120, 120), Qt::KeepAspectRatio);
        painter.drawImage(QRect((128 - fitted.width()) / 2, (128 - fitted.height()) / 2,
                                fitted.width(), fitted.height()),
                          frame, box);
    }
    return QIcon(QPixmap::fromImage(canvas));
}

HeadMenu* Pet::ensureHeadMenu()
{
    if (headMenu_) {
        return headMenu_;
    }
    headMenu_ = new HeadMenu(this);
    // The round buttons are a Qt::Popup of their own and the second entry on the §10.2 exception
    // list: the pet has to stay clickable while they are up and may go transparent again once
    // they are dismissed. The click that dismisses the popup is consumed by it, so the Hide
    // event below is the only notice the pet gets. (Qt 6.9 has no QWidget::hidden signal; the
    // event filter sees Hide with isVisible() already false, unlike QMenu::aboutToHide.)
    headMenu_->installEventFilter(this);
    // 对话 opens the speech bubble over the head. The button sits in a Qt::Popup, so it
    // has to be dismissed by hand first: a popup swallows the click that lands outside
    // it, which would eat the first click on the bubble.
    connect(headMenu_->chatButton(), &QPushButton::clicked, this, [this] {
        headMenu_->hide();
        ensureChatBubble()->openComposer();
        // Answering the user is attention: an idle bit or a trip starting while the
        // bubble is up would drag the tail across the screen.
        noteUserAttention();
    });
    // 设置 opens the AiGirls window -- the full menu lives on as the tray menu.
    connect(headMenu_->settingsButton(), &QPushButton::clicked, this, [this] {
        headMenu_->hide();
        presentMainWindow();
        noteUserAttention();
    });
    // Both quit entries go through Pet::requestQuit() (2026-12-18): the goodbye
    // plays when the moment allows, and every escape hatch quits at once.
    connect(headMenu_->quitButton(), &QPushButton::clicked, this, &Pet::requestQuit);
    return headMenu_;
}

PetChatBubble* Pet::ensureChatBubble()
{
    if (chatBubble_) {
        return chatBubble_;
    }
    chatBubble_ = new PetChatBubble(this, conversation_);
    // The third interactive surface of the pet and the third entry on the §10.2 exception
    // list: a transparent bubble cannot be typed into. It is a Qt::Tool rather than a
    // Qt::Popup, so it is dismissed by its own button, by Esc or by the dwell deadline
    // instead of by a click outside -- which is why the Hide event below is the only
    // notice the pet gets.
    chatBubble_->installEventFilter(this);
    // The expand control hands a longer conversation to the 会话 page: the same window
    // the 设置 button opens, navigated after it is on screen.
    connect(chatBubble_, &PetChatBubble::expandRequested, this, [this] {
        presentMainWindow();
        ensureMainWindow()->openChatPage();
    });
    connect(chatBubble_, &PetChatBubble::micClicked, this, &Pet::onBubbleMic);
    connect(chatBubble_, &PetChatBubble::speakClicked, this, &Pet::onBubbleSpeak);
    chatBubble_->setSpeaking(appConfig::voiceSpeak(false));
    // The voice holds the reply (2026-12-18 survey, P0): while she reads the words
    // aloud the bubble does not close, and gets a short hold when the sound stops.
    connect(this, &Pet::speakingChanged, chatBubble_, &PetChatBubble::setSpeechActive);
    chatBubble_->setSpeechActive(isSpeaking());

    return chatBubble_;
}

// The one path that brings the main window back. Both entry points need the same
// three steps, and each of them exists because of a measured failure:
//  - isVisible() is TRUE for a minimised window, so a "not visible" guard used to skip
//    the restore entirely (raise/activateWindow do not undo minimisation); showNormal()
//    un-hides AND un-minimises in one shot.
//  - framelesshelper owns this window's geometry: a manual move() before show() gets
//    corrected by its margin bookkeeping (measured 30 px vertical drift against the
//    work-area centre). waitReady() is the library's own path, and it only makes sense
//    on the first show -- an already-open window is raised, never re-centred under the
//    user's cursor.
void Pet::presentMainWindow()
{
    AiGirls* window = ensureMainWindow();
    const bool firstShow = !window->isVisible();
    window->showNormal();
    if (firstShow) {
        window->waitReady();
    }
    window->raise();
    window->activateWindow();
}

AiGirls* Pet::ensureMainWindow()
{
    if (!mainWindow_) {
        // Deliberately unparented: a top-level window owned by the pet would be
        // pulled into the pet's tool/topmost z-band and could never sit behind
        // normal work windows. QApplication still deletes it at exit.
        mainWindow_ = new AiGirls(this);
    }
    return mainWindow_;
}

void Pet::ensureTray()
{
    if (tray_) {
        return;
    }
    // The offscreen platform (and a shell without a notification area) reports
    // false here; the app then keeps its previous behaviour instead of failing.
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        qInfo().noquote() << QStringLiteral("系统托盘不可用，仅能通过角色自身与 Esc 操作。");
        return;
    }
    tray_ = new QSystemTrayIcon(this);
    tray_->setIcon(trayIconFor(sheet_));
    tray_->setToolTip(QStringLiteral("ai-girls · %1").arg(sheet_.action().id));
    // One menu, two entry points. Building a second tray menu would duplicate the
    // play/pause and topmost toggles that refreshChecks() keeps in sync, and the
    // two copies would drift.
    tray_->setContextMenu(ensureMenu());
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            bringPetToView();
        }
    });
    tray_->show();
    qInfo().noquote() << QStringLiteral("托盘已就绪：单击找回宠物，右键打开菜单。");
}

FluPMenu* Pet::ensureMenu()
{
    if (menu_) {
        refreshChecks();
        return menu_;
    }

    menu_ = new FluPMenu(this);
    // The popup takes the foreground while it is open; put the sprite back on top
    // once it goes away. aboutToHide() also covers the dismissal paths that do not
    // come back through the blocking exec().
    connect(menu_, &QMenu::aboutToHide, this, &Pet::raise);
    // The menu is on the §10.2 exception list: while it is open the window must keep receiving
    // input, and it may go transparent again once the menu is gone. The QEvent::Hide filter (see
    // Pet::eventFilter) is used, not QMenu::aboutToHide, because isVisible() is still true there,
    // which is precisely what isClickThroughSuspended() asks. Hide also covers the dismissals
    // that never come back through the blocking exec().
    menu_->installEventFilter(this);

    // Play / pause. The glyph doubles as the state indicator, because FluPMenuStyle
    // draws no check indicator.
    playToggle_ = new FluAction(FluAwesomeType::Pause, tr("暂停动画"), menu_);
    menu_->addAction(playToggle_);
    connect(playToggle_, &QAction::triggered, this, [this] { setPlaying(!playing_); });

    // Sleep / wake (2026-12-18, behaviour/RestSchedule.h): her own daily
    // rhythm, the 精华 taken from the sleeping desktop pets of the 2026-12-18
    // survey (dsh-pet's 睡觉: asleep = total quiet, a tap wakes her;
    // Mate-Engine's Sleep). The glyph doubles as the state indicator, like
    // the row above: moon while awake, sun while asleep.
    sleepToggle_ = new FluAction(FluAwesomeType::QuietHours, tr("哄睡"), menu_);
    menu_->addAction(sleepToggle_);
    connect(sleepToggle_, &QAction::triggered, this, [this] { setAsleep(!isAsleep()); });

    menu_->addSeparator();

    // Action switching: one submenu per manifest category, split into balanced
    // pages when a category cannot fit the work area (FluPMenuStyle draws no
    // CE_MenuScroller, so an over-tall popup is unreachable, not scrollable).
    // A submenu row is built as a FluAction carrying the child menu through
    // QAction::setMenu() -- exactly what QMenu::addMenu() does internally with
    // menuAction() -- because that keeps the row's glyph on the theme-refreshed
    // FluIconUtils path instead of a plain QAction.
    const QSize iconSize(menu_->getMenuItemIconWH(), menu_->getMenuItemIconWH());
    // Manifest action names follow the UI language (2026-12-14, same rule as the
    // actions page); the CJK id stays the data/matching key.
    const bool english = appConfig::language(QStringLiteral("zh-CN")) == QLatin1String("en-US");
    if (library_ && !library_->actions().isEmpty()) {
        FluPMenu* actionsMenu = new FluPMenu(tr("切换动作"), menu_);
        menu_->addAction(submenuRow(menu_, actionsMenu, tr("切换动作"), FluAwesomeType::MapLayers));

        // Group the manifest by category, first-appearance order.
        const QVector<PetAction>& actions = library_->actions();
        QVector<QPair<QString, QVector<int>>> grouped;
        for (int i = 0; i < actions.size(); ++i) {
            const QString& category = actions.at(i).category;
            bool found = false;
            for (auto& group : grouped) {
                if (group.first == category) {
                    group.second.append(i);
                    found = true;
                    break;
                }
            }
            if (!found) {
                grouped.append(qMakePair(category, QVector<int>{i}));
            }
        }

        const int budget = menuMaxRows_ > 0 ? menuMaxRows_ : menuRowBudget(menu_);
        for (const auto& group : grouped) {
            const int total = group.second.size();
            const int pages = qMax(1, (total + budget - 1) / budget);
            const int per = (total + pages - 1) / pages;
            for (int page = 0; page < pages; ++page) {
                // The Chinese category is the grouping key; the label switches columns.
                QString categoryLabel = group.first;
                if (english) {
                    const QByteArray bytes = categoryLabel.toUtf8();
                    if (const char* en = semantics::categoryEnOf(bytes.constData())) {
                        categoryLabel = QString::fromUtf8(en);
                    }
                }
                QString title = categoryLabel;
                if (pages > 1) {
                    title = QStringLiteral("%1 · %2/%3").arg(categoryLabel).arg(page + 1).arg(pages);
                }
                FluPMenu* categoryMenu = new FluPMenu(title, actionsMenu);
                FluAction* categoryRow = submenuRow(actionsMenu, categoryMenu, title, FluAwesomeType::None);
                // Transparent placeholder, same trick as the leaf items: it pins
                // this menu's icon column during its own first layout. Without it
                // m_hasIcon stays false until the first category submenu lays out
                // -- that child's sizeFromContents travels up the style proxy
                // chain with the child as widget and flips the flag here -- and
                // the next repaint then jumps every category label by the icon
                // column (measured: 5 -> 27 px on first submenu hover).
                categoryRow->setIcon(markPlaceholder(iconSize));
                actionsMenu->addAction(categoryRow);
                const int first = page * per;
                const int last = qMin(first + per, total);
                for (int i = first; i < last; ++i) {
                    const PetAction& action = actions.at(group.second.at(i));
                    // The CJK id stays the data key (lookup_ handles slug and CJK
                    // id alike); the label follows the UI language, same rule as
                    // the actions page. A semantics row is always found (the table
                    // is pinned to the manifest by --verify-assets).
                    QString label = action.id;
                    if (english) {
                        if (const semantics::Action* row = semantics::findByFile(action.file)) {
                            label = QString::fromUtf8(row->nameEn);
                        }
                    }
                    FluAction* item = new FluAction(label, categoryMenu);
                    item->setData(action.file);
                    item->setIcon(markPlaceholder(iconSize));
                    categoryMenu->addAction(item);
                    actionItems_.insert(action.file, item);
                    connect(item, &QAction::triggered, this, [this, file = action.file] { switchAction(file); });
                }
            }
        }
    }

    // Size presets.
    FluPMenu* sizeMenu = new FluPMenu(tr("大小"), menu_);
    menu_->addAction(submenuRow(menu_, sizeMenu, tr("大小"), FluAwesomeType::Zoom));
    for (qreal scale : sizeValues_) {
        FluAction* item = new FluAction(QStringLiteral("%1%").arg(int(qRound(scale * 100.0))), sizeMenu);
        item->setData(scale);
        item->setIcon(markPlaceholder(iconSize));
        sizeMenu->addAction(item);
        sizeItems_.append(item);
        connect(item, &QAction::triggered, this, [this, scale] { setDisplayScale(scale); });
    }

    // Always-on-top can be turned off so the pet hides behind working windows. Its
    // state is shown by the glyph, so the action stays non-checkable.
    topmostToggle_ = new FluAction(FluAwesomeType::Pin, tr("始终置顶"), menu_);
    menu_->addAction(topmostToggle_);
    connect(topmostToggle_, &QAction::triggered, this, [this] { setTopmost(!topmost_); });

    // Click-through, right beside 始终置顶 and deliberately independent of it: that one decides
    // whether the pet covers the window below, this one decides whether a click reaches it. The
    // FluAction ctor gives the row a glyph, so the icon column stays pinned without a separate
    // placeholder (same reason 始终置顶 needs none), and the glyph is the state indicator because
    // FluPMenuStyle draws no check indicator at all.
    clickThroughToggle_ = new FluAction(FluAwesomeType::Click, tr("点击穿透"), menu_);
    menu_->addAction(clickThroughToggle_);
    connect(clickThroughToggle_, &QAction::triggered, this,
            [this] { setClickThrough(!clickThrough_.isRequested()); });

    menu_->addSeparator();

    quitAction_ = new FluAction(balancedGlyphIcon(FluAwesomeType::ChromeClose, menu_->getMenuItemIconWH()),
                                tr("退出应用"), menu_);
    menu_->addAction(quitAction_);
    connect(quitAction_, &QAction::triggered, this, &Pet::requestQuit);

    refreshChecks();
    return menu_;
}

// Rebuild the tray menu from scratch. Manifest action names follow the UI
// language (2026-12-14) and the menu is built once and reused, so a language
// switch has to tear it down. Every FluAction is a child of menu_ (directly or
// through its submenu), so deleting the menu frees them all; the member
// pointers are cleared here and repopulated by ensureMenu(), which also runs
// refreshChecks(). Only called while the menu is closed (the settings page is
// the only runtime caller, and it cannot be reached while exec() blocks here).
void Pet::rebuildMenu()
{
    if (!menu_) {
        return;
    }
    menu_->close();
    delete menu_;
    menu_ = nullptr;
    playToggle_ = nullptr;
    topmostToggle_ = nullptr;
    clickThroughToggle_ = nullptr;
    quitAction_ = nullptr;
    sizeItems_.clear();
    actionItems_.clear();
    ensureMenu();
    if (tray_) {
        tray_->setContextMenu(menu_);
    }
}

void Pet::refreshChecks()
{
    if (!menu_) {
        return;
    }
    // FluPMenu has no view widget to ask; the style owns the icon metric and the
    // QSS sets it to 20, which is also its default.
    const int iconWH = menu_->getMenuItemIconWH();
    const QIcon placeholder = markPlaceholder(QSize(iconWH, iconWH));
    if (playToggle_) {
        playToggle_->setText(playing_ ? tr("暂停动画") : tr("继续动画"));
        // setAwesomeType() re-renders the glyph for the active theme.
        playToggle_->setAwesomeType(playing_ ? FluAwesomeType::Pause : FluAwesomeType::Play);
    }
    if (sleepToggle_) {
        sleepToggle_->setText(isAsleep() ? tr("叫醒") : tr("哄睡"));
        sleepToggle_->setAwesomeType(isAsleep() ? FluAwesomeType::Brightness
                                                : FluAwesomeType::QuietHours);
    }
    if (topmostToggle_) {
        topmostToggle_->setAwesomeType(topmost_ ? FluAwesomeType::PinnedFill : FluAwesomeType::Pin);
    }
    if (clickThroughToggle_) {
        // Glyph as the state indicator, like the toggle above it. TouchPointer reads as "the
        // pointer carries on through to what is under the pet", Click as "the pet takes it".
        // isRequested() and not the transient applied flag: the menu marks what the user chose,
        // not whether the grace window happens to be open at this instant.
        clickThroughToggle_->setAwesomeType(clickThrough_.isRequested() ? FluAwesomeType::TouchPointer
                                                                       : FluAwesomeType::Click);
    }
    for (FluAction* item : sizeItems_) {
        setMenuMark(item, qFuzzyCompare(item->data().toDouble(), displayScale_), placeholder);
    }
    // The marker follows the base action, never the sheet currently on screen: an
    // idle bit or the drag reaction borrowing the stage must not move the CheckMark.
    for (auto it = actionItems_.constBegin(); it != actionItems_.constEnd(); ++it) {
        setMenuMark(it.value(), it.key() == baseFile_, placeholder);
    }
}

void Pet::playAction(const QString& file)
{
    // Thin public façade for the main window's action page. Deliberately no logic of its
    // own: the tray menu and the page must not grow two different notions of "play this",
    // and switchAction() already covers picking the action that is already the base.
    switchAction(file);
}

void Pet::switchAction(const QString& key)
{
    if (!library_) {
        return;
    }
    const PetAction* action = library_->find(key);
    if (!action) {
        qWarning().noquote() << QStringLiteral("动作清单里找不到：%1").arg(key);
        return;
    }
    // A direct order is not a lullaby (2026-12-18): picking an action for a
    // sleeping pet wakes her first, then takes the pick -- including picking
    // the base again, which is a wake plus a hand-back. The pick replaces the
    // sleep pose the way it replaces any other override; no startled round
    // here -- the order supersedes it on purpose.
    if (isAsleep()) {
        applySleepState(false);
    }
    // An explicit pick becomes the new base. The comparison is against baseFile_,
    // not the sheet on screen, which may be an idle bit that is about to be
    // replaced anyway; picking the base again just hands the stage back.
    if (action->file == baseFile_) {
        endOverride();
        noteUserAttention();
        return;
    }
    requestSheet(action->file, Wanted::Base);
}

bool Pet::captureHeadMenuTo(const QString& path)
{
    HeadMenu* menu = ensureHeadMenu();
    // No layout on this widget, so adjustSize() would leave it at 0x0 and the grab
    // would come back empty. arrange() is the same maths popUp() uses.
    menu->arrange();
    const QPixmap pixmap = menu->grab();
    if (pixmap.isNull() || !pixmap.save(path)) {
        qWarning().noquote() << QStringLiteral("导出头顶按钮失败：%1").arg(path);
        return false;
    }
    qInfo().noquote() << QStringLiteral("已导出头顶按钮：%1（%2x%3）").arg(path).arg(pixmap.width()).arg(pixmap.height());
    return true;
}

bool Pet::captureMenuTo(const QString& path)
{
    FluPMenu* menu = ensureMenu();
    menu->show();
    menu->adjustSize();
    const QPixmap pixmap = menu->grab();
    menu->hide();
    if (pixmap.isNull()) {
        qWarning().noquote() << QStringLiteral("菜单截图为空");
        return false;
    }
    if (!pixmap.save(path)) {
        qWarning().noquote() << QStringLiteral("菜单截图保存失败：%1").arg(path);
        return false;
    }
    qInfo().noquote() << QStringLiteral("菜单已导出：%1（%2x%3）").arg(path).arg(pixmap.width()).arg(pixmap.height());
    return true;
}

QString Pet::menuTreeText()
{
    FluPMenu* menu = ensureMenu();
    const int budget = menuMaxRows_ > 0 ? menuMaxRows_ : menuRowBudget(menu);
    QString text;
    QTextStream stream(&text);
    // Text, not pixels: this stays runnable under offscreen, where --menu-shot
    // cannot be trusted (no CJK font fallback). The counts are the evidence that
    // an over-tall category was split into pages.
    stream << QStringLiteral("菜单行预算：%1\n").arg(budget);
    const auto topLevel = menu->actions();
    for (QAction* action : topLevel) {
        if (action->isSeparator()) {
            stream << QStringLiteral("---\n");
            continue;
        }
        QMenu* sub = action->menu();
        if (!sub) {
            stream << QStringLiteral("- %1\n").arg(action->text());
            continue;
        }
        stream << QStringLiteral("* %1 (%2)\n").arg(action->text()).arg(sub->actions().size());
        const auto rows = sub->actions();
        for (QAction* row : rows) {
            QMenu* leaf = row->menu();
            if (leaf) {
                stream << QStringLiteral("    - %1 (%2)\n").arg(row->text()).arg(leaf->actions().size());
            } else {
                stream << QStringLiteral("    - %1\n").arg(row->text());
            }
        }
    }
    return text;
}

void Pet::contextMenuEvent(QContextMenuEvent* event)
{
    Q_UNUSED(event)
    // The direct menu popup is gone: right click now shows the three round
    // buttons above the head, and 设置 opens the same FluPMenu from there.
    ensureHeadMenu()->popUp();
    // Opening the buttons counts as attention: the pet should not start an idle
    // bit right after the user dismissed them. Same for a trip -- the popup is in the
    // busy list, and the countdown has to be pushed past it or it would fire on every
    // click while the menu is up and never arm a walk again.
    noteUserAttention();
}

bool Pet::captureChatBubbleTo(const QString& path)
{
    return ensureChatBubble()->captureTo(path);
}
