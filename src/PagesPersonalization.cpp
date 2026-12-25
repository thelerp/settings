#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QQuickPaintedItem>
#include <QTime>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

struct AccentOption {
  const char* key;
  const char* name;
  const char* darkHex;
  const char* lightHex;
};

constexpr AccentOption kAccents[] = {
    {"scarlet", "Scarlet", "#FF402C", "#E03B20"},
    {"blue", "Blue", "#3584E4", "#1C71D8"},
    {"teal", "Teal", "#2190A4", "#1A7A8C"},
    {"green", "Green", "#3A944A", "#2E7D3C"},
    {"amber", "Yellow", "#C88800", "#B37700"},
    {"orange", "Orange", "#ED5B00", "#D95200"},
    {"pink", "Pink", "#D56199", "#C24B85"},
    {"purple", "Purple", "#9141AC", "#81369B"},
    {"slate", "Slate", "#6F8396", "#5E7184"},
};

QString accentHexForTheme(const AccentOption& opt, bool isDark) {
  return QString::fromLatin1(isDark ? opt.darkHex : opt.lightHex);
}

int activeAccentIndex(const QColor& active) {
  const QString cur = active.name(QColor::HexRgb).toLower();
  for (int i = 0; i < static_cast<int>(std::size(kAccents)); ++i) {
    if (cur == QString::fromLatin1(kAccents[i].darkHex).toLower() ||
        cur == QString::fromLatin1(kAccents[i].lightHex).toLower()) {
      return i;
    }
  }
  return 0;
}

QString activeAccentDisplayName(const QColor& active) {
  const QString cur = active.name(QColor::HexRgb).toLower();
  for (const auto& opt : kAccents) {
    if (cur == QString::fromLatin1(opt.darkHex).toLower() ||
        cur == QString::fromLatin1(opt.lightHex).toLower()) {
      return QString::fromLatin1(opt.name);
    }
  }
  return QStringLiteral("Custom");
}

void paintMiniDesktopHalf(QPainter& p, qreal w, qreal h, bool dark, const QColor& accent) {
  const Palette pal = Theme::paletteFor(dark, accent);
  p.fillRect(QRectF(0, 0, w, h), pal.windowBg);

  const qreal sbW = 56.0;
  p.fillRect(QRectF(0, 0, sbW, h), pal.sidebarBg);

  p.setPen(Qt::NoPen);
  p.setBrush(pal.surface);
  p.drawRoundedRect(QRectF(8, 10, 40, 8), 3.0, 3.0);

  p.setBrush(pal.surfaceActive);
  p.drawRoundedRect(QRectF(8, 24, 40, 9), 3.5, 3.5);
  p.setBrush(pal.text);
  p.drawRoundedRect(QRectF(13, 27.25, 20, 2.5), 1.25, 1.25);

  p.setBrush(pal.surfaceHighest);
  p.drawRoundedRect(QRectF(13, 39, 26, 2.5), 1.25, 1.25);
  p.drawRoundedRect(QRectF(13, 47.5, 30, 2.5), 1.25, 1.25);
  p.drawRoundedRect(QRectF(13, 56, 22, 2.5), 1.25, 1.25);

  const qreal cx = sbW;
  const qreal cw = w - sbW;

  p.setBrush(pal.surfaceHigh);
  for (int i = 0; i < 3; ++i) {
    const qreal rx = w - 10.0 - (3 - i) * 5.0 - (2 - i) * 3.0;
    p.drawEllipse(QRectF(rx, 8.0, 5.0, 5.0));
  }

  p.setBrush(pal.textSecondary);
  p.drawRoundedRect(QRectF(cx + 10, 9, 34, 4), 2.0, 2.0);

  const QRectF c1(cx + 10, 21, cw - 20, 30);
  p.setBrush(pal.surface);
  p.drawRoundedRect(c1, Tokens::Radius::Sm, Tokens::Radius::Sm);
  p.setBrush(pal.textMuted);
  p.drawRoundedRect(QRectF(c1.left() + 8, c1.top() + 8, 34, 3), 1.5, 1.5);
  p.setBrush(pal.surfaceHighest);
  p.drawRoundedRect(QRectF(c1.left() + 8, c1.top() + 16, 48, 2.5), 1.25, 1.25);

  const QRectF tog(c1.right() - 8 - 14, c1.center().y() - 4.0, 14, 8);
  p.setBrush(pal.accent);
  p.drawRoundedRect(tog, Tokens::Radius::Xs, Tokens::Radius::Xs);
  p.setBrush(pal.controlThumb);
  p.drawEllipse(QRectF(tog.right() - 1.25 - 5.5, tog.center().y() - 2.75, 5.5, 5.5));

  const QRectF c2(cx + 10, 57, cw - 20, 24);
  p.setBrush(pal.surface);
  p.drawRoundedRect(c2, Tokens::Radius::Sm, Tokens::Radius::Sm);
  p.setBrush(pal.textSubtle);
  p.drawRoundedRect(QRectF(c2.left() + 8, c2.center().y() - 1.5, 42, 3), 1.5, 1.5);
  p.setBrush(pal.surfaceHigh);
  p.drawRoundedRect(QRectF(c2.right() - 8 - 22, c2.center().y() - 4.0, 22, 8), 3.0, 3.0);
}

void paintCornerCheckBadge(QPainter& p, qreal rightEdge, qreal bottomEdge, qreal margin,
                           const QColor& accent, qreal dpr) {
  const qreal sz = snapPhys(18.0, dpr);
  const QRectF badge = snapPhysRect(QRectF(rightEdge - margin - sz, bottomEdge - margin - sz, sz, sz), dpr);
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(accent);
  p.drawEllipse(badge);

  QPen chk(Theme::readableOn(accent), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(chk);
  p.setBrush(Qt::NoBrush);
  const QPointF c = badge.center();
  QPainterPath path;
  path.moveTo(c.x() - 3.6, c.y() + 0.1);
  path.lineTo(c.x() - 1.0, c.y() + 2.8);
  path.lineTo(c.x() + 3.9, c.y() - 2.5);
  p.drawPath(path);
  p.restore();
}

// Native live-width MiniDesktop preview item.
class MiniDesktopItem final : public QQuickPaintedItem {
public:
  MiniDesktopItem(QString modeId, bool selected, QQuickItem* parent = nullptr)
      : QQuickPaintedItem(parent)
      , m_modeId(std::move(modeId))
      , m_selected(selected) {
    setAntialiasing(true);
    setImplicitHeight(92.0);
    setHeight(92.0);
    connect(&Theme::instance(), &Theme::changed, this, [this]() { update(); });
  }

  void setSelected(bool selected) {
    if (m_selected == selected) return;
    m_selected = selected;
    update();
  }

  void paint(QPainter* p) override {
    const qreal w = width();
    const qreal h = height();
    if (w <= 2.0 || h <= 2.0) return;

    const qreal dpr = itemDpr(this);
    const QRectF bounds = snapPhysRect(QRectF(0.0, 0.0, w, h), dpr);
    const qreal innerR = Tokens::Radius::concentric(Tokens::Radius::Card, Tokens::Space::Xs);
    const QColor accent = resolveColor(ColorRole::Accent);
    p->setRenderHint(QPainter::Antialiasing, true);

    QPainterPath clip;
    clip.addRoundedRect(bounds, innerR, innerR);
    p->setClipPath(clip);

    if (m_modeId == QLatin1String("auto")) {
      const qreal half = snapPhys(bounds.width() * 0.5, dpr);
      p->save();
      p->setClipRect(QRectF(0.0, 0.0, half, bounds.height()), Qt::IntersectClip);
      paintMiniDesktopHalf(*p, bounds.width(), bounds.height(), false, accent);
      p->restore();

      p->save();
      p->setClipRect(QRectF(half, 0.0, bounds.width() - half, bounds.height()), Qt::IntersectClip);
      paintMiniDesktopHalf(*p, bounds.width(), bounds.height(), true, accent);
      p->restore();
    } else {
      paintMiniDesktopHalf(*p, bounds.width(), bounds.height(), m_modeId == QLatin1String("dark"), accent);
    }

    if (m_selected) {
      paintCornerCheckBadge(*p, bounds.width(), bounds.height(), 7.0, accent, dpr);
    }
  }

protected:
  void itemChange(ItemChange change, const ItemChangeData& value) override {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) update();
  }

private:
  QString m_modeId;
  bool m_selected = false;
};

struct MiniDesktopCardHandle {
  FlexItem* outer = nullptr;
  FlexItem* ring = nullptr;
  MiniDesktopItem* mini = nullptr;
  Label* label = nullptr;

  void setSelected(bool selected) const {
    if (ring) ring->setBorder(selected ? ColorRole::Accent : ColorRole::Transparent, Tokens::Border::Ring);
    if (mini) mini->setSelected(selected);
    if (label) {
      label->setFontWeight(selected ? QFont::Medium : QFont::Normal);
      label->setColorRole(selected ? ColorRole::Text : ColorRole::TextMuted);
    }
  }
};

MiniDesktopCardHandle buildMiniDesktopCard(const QString& label, const QString& modeId, bool selected,
                                           std::function<void()> onSelect) {
  auto* outer = new FlexItem(FlexDirection::Column);
  outer->setSpacing(Tokens::Space::Sm);
  outer->setAlign(FlexAlign::Stretch);

  auto* ring = new FlexItem(FlexDirection::Row);
  ring->setFixedHeight(100.0);
  ring->setPadding(Tokens::Space::Xs, Tokens::Space::Xs);
  ring->setBackground(ColorRole::Transparent, Tokens::Radius::Card);
  ring->setBorder(selected ? ColorRole::Accent : ColorRole::Transparent, Tokens::Border::Ring);
  ring->setOnClick(std::move(onSelect));

  auto* mini = new MiniDesktopItem(modeId, selected);
  ring->addChild(mini, 1.0);
  outer->addChild(ring, 0.0);

  auto* lbl = new Label();
  lbl->setText(label);
  lbl->setFontSize(Tokens::Type::BodySm);
  lbl->setFontWeight(selected ? QFont::Medium : QFont::Normal);
  lbl->setColorRole(selected ? ColorRole::Text : ColorRole::TextMuted);
  auto* lblWrap = new FlexItem(FlexDirection::Row);
  lblWrap->setPadding(Tokens::Space::None, Tokens::Space::Xs);
  lblWrap->addChild(lbl, 0.0);
  outer->addChild(lblWrap, 0.0);
  return {outer, ring, mini, lbl};
}

// Native live-width Hero Wallpaper canvas: crisp Cover-cropped photo + tokenized scrim pill.
class WallpaperHeroItem final : public QQuickPaintedItem {
public:
  explicit WallpaperHeroItem(QQuickItem* parent = nullptr)
      : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    setImplicitHeight(168.0);
    setHeight(168.0);
    connect(&Theme::instance(), &Theme::changed, this, [this]() { update(); });
  }

  void setContent(const QImage& img, const QString& caption) {
    m_img = img;
    m_caption = caption;
    update();
  }

  void paint(QPainter* p) override {
    const qreal w = width();
    const qreal h = height();
    if (w <= 2.0 || h <= 2.0) return;

    const qreal dpr = itemDpr(this);
    const QRectF bounds = snapPhysRect(QRectF(0.0, 0.0, w, h), dpr);
    const qreal innerR = Tokens::Radius::concentric(Tokens::Radius::Card, Tokens::Space::Xs);

    p->setRenderHint(QPainter::Antialiasing, true);
    p->setRenderHint(QPainter::SmoothPixmapTransform, true);

    QPainterPath clip;
    clip.addRoundedRect(bounds, innerR, innerR);
    p->setClipPath(clip);

    p->fillRect(bounds, resolveColor(ColorRole::SurfaceHigh));
    if (!m_img.isNull()) {
      const qreal sx = bounds.width() / static_cast<qreal>(m_img.width());
      const qreal sy = bounds.height() / static_cast<qreal>(m_img.height());
      const qreal s = std::max(sx, sy);
      const qreal dw = m_img.width() * s;
      const qreal dh = m_img.height() * s;
      p->drawImage(snapPhysRect(QRectF((bounds.width() - dw) * 0.5, (bounds.height() - dh) * 0.5, dw, dh), dpr), m_img);
    }

    QFont f(Theme::instance().fontFamily());
    f.setPixelSize(Tokens::Type::Label);
    f.setWeight(QFont::Medium);
    p->setFont(f);
    const QFontMetricsF fm(f);
    const QString shown = fm.elidedText(m_caption, Qt::ElideMiddle, bounds.width() - 44.0);
    const qreal pillW = std::min(bounds.width() - Tokens::Space::Xxl,
                                 std::ceil(fm.horizontalAdvance(shown)) + Tokens::Space::Xl);
    const QRectF pill = snapPhysRect(QRectF(Tokens::Space::Md, bounds.height() - Tokens::Space::Md - 26.0, pillW, 26.0), dpr);
    const QColor scrimBg = resolveColor(ColorRole::Scrim);
    p->setPen(Qt::NoPen);
    p->setBrush(scrimBg);
    p->drawRoundedRect(pill, Tokens::Radius::Sm, Tokens::Radius::Sm);
    p->setPen(Theme::readableOn(scrimBg));
    p->drawText(pill, Qt::AlignCenter, shown);
  }

protected:
  void itemChange(ItemChange change, const ItemChangeData& value) override {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) update();
  }

private:
  QImage m_img;
  QString m_caption;
};

// Native live-width Wallpaper Gallery Tile (concentric inside Card ring).
class WallpaperTileItem final : public QQuickPaintedItem {
public:
  explicit WallpaperTileItem(QQuickItem* parent = nullptr)
      : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    connect(&Theme::instance(), &Theme::changed, this, [this]() { update(); });
  }

  void setContent(const QImage& img, bool selected) {
    m_img = img;
    m_selected = selected;
    update();
  }

  void setSelected(bool selected) {
    if (m_selected == selected) return;
    m_selected = selected;
    update();
  }

  void paint(QPainter* p) override {
    const qreal w = width();
    const qreal h = height();
    if (w <= 2.0 || h <= 2.0) return;

    const qreal dpr = itemDpr(this);
    const QRectF bounds = snapPhysRect(QRectF(0.0, 0.0, w, h), dpr);
    const qreal innerR = Tokens::Radius::concentric(Tokens::Radius::Card, Tokens::Space::Xs);

    p->setRenderHint(QPainter::Antialiasing, true);
    p->setRenderHint(QPainter::SmoothPixmapTransform, true);

    QPainterPath clip;
    clip.addRoundedRect(bounds, innerR, innerR);
    p->setClipPath(clip);

    p->fillRect(bounds, resolveColor(ColorRole::SurfaceHigh));
    if (!m_img.isNull()) {
      const qreal sx = bounds.width() / static_cast<qreal>(m_img.width());
      const qreal sy = bounds.height() / static_cast<qreal>(m_img.height());
      const qreal s = std::max(sx, sy);
      const qreal dw = m_img.width() * s;
      const qreal dh = m_img.height() * s;
      p->drawImage(snapPhysRect(QRectF((bounds.width() - dw) * 0.5, (bounds.height() - dh) * 0.5, dw, dh), dpr), m_img);
    }

    if (m_selected) {
      paintCornerCheckBadge(*p, bounds.width(), bounds.height(), 6.0, resolveColor(ColorRole::Accent), dpr);
    }
  }

protected:
  void itemChange(ItemChange change, const ItemChangeData& value) override {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) update();
  }

private:
  QImage m_img;
  bool m_selected = false;
};

} // namespace

// Appearance Page
void buildAppearancePage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  const bool isDark = Theme::instance().isDark();
  const QString curMode = be->getString(QStringLiteral("appearance"), QStringLiteral("appearanceMode"),
                                        isDark ? QStringLiteral("dark") : QStringLiteral("light"));

  // Card 1: Interface Theme (Dark | Light | System) - native Card, in-place selection update
  auto* modeRow = new FlexItem(FlexDirection::Row);
  modeRow->setSpacing(Tokens::Space::Md);

  auto modeCards = std::make_shared<std::vector<MiniDesktopCardHandle>>();
  auto colorRowPtr = std::make_shared<ColorRow*>(nullptr);
  auto syncThemeCards = [modeCards, colorRowPtr](const QString& mode, bool dark) {
    if (modeCards->size() == 3) {
      (*modeCards)[0].setSelected(mode != QLatin1String("auto") && dark);
      (*modeCards)[1].setSelected(mode != QLatin1String("auto") && !dark);
      (*modeCards)[2].setSelected(mode == QLatin1String("auto"));
    }
    if (*colorRowPtr) {
      std::vector<QColor> swatches;
      swatches.reserve(std::size(kAccents));
      for (const auto& acc : kAccents) swatches.emplace_back(accentHexForTheme(acc, dark));
      const int curIdx = (*colorRowPtr)->selectedIndex();
      (*colorRowPtr)->setColors(swatches);
      (*colorRowPtr)->setSelectedIndex(curIdx);
    }
  };

  auto pickMode = [be, syncThemeCards](const QString& m) {
    QVariantMap p;
    p.insert(QStringLiteral("appearanceMode"), m);
    bool nextDark = Theme::instance().isDark();
    if (m == QLatin1String("dark")) {
      nextDark = true;
    } else if (m == QLatin1String("light")) {
      nextDark = false;
    } else if (m == QLatin1String("auto")) {
      const int h = QTime::currentTime().hour();
      nextDark = (h < 7 || h >= 19);
    }
    p.insert(QStringLiteral("darkMode"), nextDark);
    be->patch(QStringLiteral("appearance"), p);
    syncThemeCards(m, nextDark);
  };

  modeCards->push_back(buildMiniDesktopCard(QStringLiteral("Dark"), QStringLiteral("dark"),
                                            curMode != QLatin1String("auto") && isDark,
                                            [pickMode]() { pickMode(QStringLiteral("dark")); }));
  modeCards->push_back(buildMiniDesktopCard(QStringLiteral("Light"), QStringLiteral("light"),
                                            curMode != QLatin1String("auto") && !isDark,
                                            [pickMode]() { pickMode(QStringLiteral("light")); }));
  modeCards->push_back(buildMiniDesktopCard(QStringLiteral("System"), QStringLiteral("auto"),
                                            curMode == QLatin1String("auto"),
                                            [pickMode]() { pickMode(QStringLiteral("auto")); }));
  for (const auto& c : *modeCards) modeRow->addChild(c.outer, 1.0);
  makeContentCard(root, modeRow, QStringLiteral("Interface theme"));

  // Group 2: Native ColorRow for Accent color picker
  auto* styleGroup = makeGroup(root, QStringLiteral("Accent Color"));
  const QColor activeAccentColor = resolveColor(ColorRole::Accent);

  std::vector<QColor> accentSwatches;
  accentSwatches.reserve(std::size(kAccents));
  for (const auto& acc : kAccents) {
    accentSwatches.emplace_back(accentHexForTheme(acc, isDark));
  }

  auto* colorRow = new ColorRow();
  *colorRowPtr = colorRow;
  colorRow->setIcon(IconId::Palette, ColorRole::TextMuted);
  colorRow->setTitle(QStringLiteral("Accent color"));
  colorRow->setSubtitle(activeAccentDisplayName(activeAccentColor));
  colorRow->setColors(accentSwatches);
  colorRow->setSelectedIndex(activeAccentIndex(activeAccentColor));
  colorRow->setOnSelected([be, colorRow](int idx, const QColor&) {
    if (idx < 0 || idx >= static_cast<int>(std::size(kAccents))) return;
    const auto& acc = kAccents[idx];
    const QString key = QString::fromLatin1(acc.key);
    const QString hex = accentHexForTheme(acc, Theme::instance().isDark());
    colorRow->setSubtitle(QString::fromLatin1(acc.name));
    if (key == QLatin1String("scarlet")) {
      be->set(QStringLiteral("appearance"), QStringLiteral("accent"), QString());
      Theme::instance().clearAccentOverride();
    } else {
      be->set(QStringLiteral("appearance"), QStringLiteral("accent"), hex);
    }
  });
  styleGroup->addRow(colorRow);

  QObject::connect(&Theme::instance(), &Theme::changed, ctx.pageScope, [be, syncThemeCards]() {
    const bool dark = Theme::instance().isDark();
    const QString m = be->getString(QStringLiteral("appearance"), QStringLiteral("appearanceMode"),
                                    dark ? QStringLiteral("dark") : QStringLiteral("light"));
    syncThemeCards(m, dark);
  });

  // Group 3: Global Typography (searchable O(1) VirtualList picker)
  auto* fontsGroup = makeGroup(root, QStringLiteral("Typography"));
  auto curSans = std::make_shared<QString>(be->currentSansFont());
  auto curSerif = std::make_shared<QString>(be->currentSerifFont());
  auto curMono = std::make_shared<QString>(be->currentMonoFont());

  struct FontPickerRow final : VirtualRow {
    FlexItem* root = nullptr;
    Icon* checkIc = nullptr;
    Label* nameLbl = nullptr;
    std::shared_ptr<QStringList> items;
    QString activeName;
    std::function<void(const QString&)> onPick;

    QQuickItem* rootItem() const noexcept override { return root; }
    void bind(int index) override {
      boundIndex = index;
      if (!items || index < 0 || index >= items->size()) return;
      const QString& fam = (*items)[index];
      const bool active = (fam.compare(activeName, Qt::CaseInsensitive) == 0);
      root->setBackgroundRole(active ? ColorRole::SurfaceHigh : ColorRole::Transparent);
      checkIc->setVisibleInLayout(active);
      nameLbl->setText(fam);
      nameLbl->setFontWeight(active ? QFont::Medium : QFont::Normal);
    }
  };

  auto openFontPicker = [be](QQuickItem* anchorItem, const QString& title, const QString& currentVal,
                             bool monoDefault, std::function<void(const QString&)> onChosen) {
    auto* win = anchorItem ? qobject_cast<Window*>(anchorItem->window()) : nullptr;
    if (!win || !anchorItem) return;
    auto allFonts = std::make_shared<QStringList>(be->installedFonts(false));
    auto monoFonts = std::make_shared<QStringList>(monoDefault ? be->installedFonts(true) : QStringList{});
    auto filtered = std::make_shared<QStringList>(monoDefault && !monoFonts->isEmpty() ? *monoFonts : *allFonts);
    auto monoOnly = std::make_shared<bool>(monoDefault && !monoFonts->isEmpty());

    auto* pop = new FlexItem(FlexDirection::Column);
    pop->setBackground(ColorRole::PopoverBg, Tokens::Radius::Card);
    pop->setPadding(Tokens::Space::Md, Tokens::Space::Md);
    pop->setSpacing(Tokens::Space::Sm);
    pop->setFixedWidth(300.0);
    pop->setFixedHeight(380.0);

    auto* topRow = new FlexItem(FlexDirection::Row);
    topRow->setAlign(FlexAlign::Center);
    topRow->setSpacing(Tokens::Space::Sm);
    auto* ttl = new Label();
    ttl->setText(title);
    ttl->setFontSize(Tokens::Type::BodySm);
    ttl->setFontWeight(QFont::DemiBold);
    ttl->setColorRole(ColorRole::Text);
    topRow->addChild(ttl, 1.0);

    Chip* scopeChip = nullptr;
    if (monoDefault && !monoFonts->isEmpty()) {
      scopeChip = new Chip();
      scopeChip->setText(QStringLiteral("Mono only"));
      scopeChip->setCheckable(true);
      scopeChip->setChecked(true);
      topRow->addChild(scopeChip, 0.0);
    }
    pop->addChild(topRow, 0.0);

    auto* search = new SearchField();
    search->setPlaceholder(QStringLiteral("Search %1 fonts…").arg(filtered->size()));
    search->setShowNavigation(false);
    pop->addChild(search, 0.0);

    auto* list = new VirtualList();
    list->setRowHeight(Tokens::ControlSize::Md);
    list->setSpacing(Tokens::Space::Xxs);
    list->setRowFactory([win, filtered, currentVal, onChosen](QQuickItem* parent) -> std::unique_ptr<VirtualRow> {
      auto r = std::make_unique<FontPickerRow>();
      r->items = filtered;
      r->activeName = currentVal;
      r->onPick = onChosen;
      r->root = new FlexItem(FlexDirection::Row, parent);
      r->root->setPadding(Tokens::Space::None, Tokens::Space::Md);
      r->root->setSpacing(Tokens::Space::Sm);
      r->root->setAlign(FlexAlign::Center);
      r->root->setRadius(Tokens::Radius::Md);
      r->root->setHoverRole(ColorRole::Surface);

      r->checkIc = new Icon();
      r->checkIc->setIcon(IconId::Check);
      r->checkIc->setSize(13.0);
      r->checkIc->setColorRole(ColorRole::Accent);
      r->checkIc->setVisibleInLayout(false);
      r->root->addChild(r->checkIc, 0.0);

      r->nameLbl = new Label();
      r->nameLbl->setFontSize(Tokens::Type::BodySm);
      r->nameLbl->setColorRole(ColorRole::Text);
      r->nameLbl->setElide(TextElide::Right);
      r->root->addChild(r->nameLbl, 1.0);

      FontPickerRow* raw = r.get();
      r->root->setOnClick([win, raw]() {
        if (!raw->items || raw->boundIndex < 0 || raw->boundIndex >= raw->items->size()) return;
        const QString picked = (*raw->items)[raw->boundIndex];
        auto cb = raw->onPick;
        win->hideOverlay();
        if (cb) cb(picked);
      });
      return r;
    });
    pop->addChild(list, 1.0);

    auto applyQuery = [list, filtered, allFonts, monoFonts, monoOnly](const QString& q) {
      const QString needle = q.trimmed();
      const QStringList& src = *monoOnly ? *monoFonts : *allFonts;
      filtered->clear();
      filtered->reserve(src.size());
      for (const QString& f : src) {
        if (needle.isEmpty() || f.contains(needle, Qt::CaseInsensitive)) filtered->append(f);
      }
      list->setCount(static_cast<int>(filtered->size()));
    };

    search->setOnTextChanged(applyQuery);
    if (scopeChip) {
      scopeChip->setOnToggled([scopeChip, search, monoOnly, applyQuery](bool checked) {
        *monoOnly = checked;
        scopeChip->setText(*monoOnly ? QStringLiteral("Mono only") : QStringLiteral("All fonts"));
        applyQuery(search->text());
      });
    }

    applyQuery({});
    int activeIdx = -1;
    for (int i = 0; i < filtered->size(); ++i) {
      if ((*filtered)[i].compare(currentVal, Qt::CaseInsensitive) == 0) {
        activeIdx = i;
        break;
      }
    }

    pop->setSize(QSizeF(300.0, 380.0));
    pop->relayout(true);
    const QPointF anchor = anchorItem->mapToScene(QPointF(anchorItem->width() - 300.0, anchorItem->height() + Tokens::Space::Sm));
    const qreal cx = std::clamp(anchor.x(), Tokens::Space::Md, std::max<qreal>(Tokens::Space::Md, win->width() - 312.0));
    const qreal cy = std::clamp(anchor.y(), Tokens::Space::Md, std::max<qreal>(Tokens::Space::Md, win->height() - 392.0));
    win->showOverlay(pop, QPointF(cx, cy), false);
    if (activeIdx >= 0) list->scrollToIndex(activeIdx);
    search->focusInput();
  };

  auto addFontPickerRow = [fontsGroup, openFontPicker](const QString& label, const QString& desc,
                                                       const std::shared_ptr<QString>& curPtr, bool monoDefault,
                                                       std::function<void(const QString&)> onChosen) {
    auto* pill = new FlexItem(FlexDirection::Row);
    pill->setBackground(ColorRole::Transparent, Tokens::Radius::Md);
    pill->setHoverRole(ColorRole::HoverOverlay);
    pill->setPadding(Tokens::Space::None, Tokens::Space::Md);
    pill->setSpacing(Tokens::Space::Sm);
    pill->setAlign(FlexAlign::Center);
    pill->setFixedHeight(Tokens::ControlSize::Md);

    auto* valLbl = new Label();
    valLbl->setText(*curPtr);
    valLbl->setFontSize(Tokens::Type::BodySm);
    valLbl->setColorRole(ColorRole::Text);
    valLbl->setElide(TextElide::Right);
    pill->addChild(valLbl, 0.0);

    auto* chev = new Icon();
    chev->setIcon(IconId::ChevD);
    chev->setSize(Tokens::Type::BodySm);
    chev->setColorRole(ColorRole::TextSecondary);
    pill->addChild(chev, 0.0);

    pill->setOnClick([pill, valLbl, label, curPtr, monoDefault, openFontPicker, onChosen]() {
      openFontPicker(pill, label, *curPtr, monoDefault,
                     [pill, valLbl, curPtr, onChosen](const QString& picked) {
                       *curPtr = picked;
                       valLbl->setText(picked);
                       pill->markLayoutDirty();
                       if (onChosen) onChosen(picked);
                     });
    });
    addActionRow(fontsGroup, label, desc, pill);
  };

  addFontPickerRow(QStringLiteral("Sans-serif font"),
                   QStringLiteral("Global interface and UI typeface across apps & web"),
                   curSans, false,
                   [be, curSans, curSerif, curMono](const QString&) {
                     be->applyGlobalFonts(*curSans, *curSerif, *curMono);
                   });
  addFontPickerRow(QStringLiteral("Serif font"),
                   QStringLiteral("Global document and reading serif typeface"),
                   curSerif, false,
                   [be, curSans, curSerif, curMono](const QString&) {
                     be->applyGlobalFonts(*curSans, *curSerif, *curMono);
                   });
  addFontPickerRow(QStringLiteral("Monospace font"),
                   QStringLiteral("Global code, editor and terminal fixed-width typeface"),
                   curMono, true,
                   [be, curSans, curSerif, curMono](const QString&) {
                     be->applyGlobalFonts(*curSans, *curSerif, *curMono);
                   });

  // Group 4: Global Icon Pack & Cursor
  auto* iconsGroup = makeGroup(root, QStringLiteral("Icons & Pointer"));

  const QString curIcon = be->currentIconTheme();
  QStringList iconPacksQ = be->installedIconThemes();
  if (!curIcon.isEmpty() && !iconPacksQ.contains(curIcon, Qt::CaseInsensitive)) iconPacksQ.prepend(curIcon);
  if (iconPacksQ.isEmpty()) iconPacksQ.append(QStringLiteral("hicolor"));
  std::vector<QString> iconPacks(iconPacksQ.begin(), iconPacksQ.end());
  int iconIdx = 0;
  for (int i = 0; i < static_cast<int>(iconPacks.size()); ++i) {
    if (iconPacks[static_cast<std::size_t>(i)].compare(curIcon, Qt::CaseInsensitive) == 0) {
      iconIdx = i;
      break;
    }
  }
  addComboRow(iconsGroup, QStringLiteral("Icon pack"),
              QStringLiteral("Global folder, file and application icons (GTK, Qt & Lerp apps)"),
              iconPacks, iconIdx,
              [be, iconPacks](int idx) {
                if (idx >= 0 && idx < static_cast<int>(iconPacks.size())) {
                  be->applyGlobalIconTheme(iconPacks[static_cast<std::size_t>(idx)]);
                }
              });

  auto curCursor = std::make_shared<QString>(be->currentCursorTheme());
  auto curCursorSz = std::make_shared<int>(be->currentCursorSize());
  QStringList cursorThemesQ = be->installedCursorThemes();
  if (!curCursor->isEmpty() && !cursorThemesQ.contains(*curCursor, Qt::CaseInsensitive)) cursorThemesQ.prepend(*curCursor);
  if (cursorThemesQ.isEmpty()) cursorThemesQ.append(QStringLiteral("default"));
  std::vector<QString> cursorThemes(cursorThemesQ.begin(), cursorThemesQ.end());
  int cursorIdx = 0;
  for (int i = 0; i < static_cast<int>(cursorThemes.size()); ++i) {
    if (cursorThemes[static_cast<std::size_t>(i)].compare(*curCursor, Qt::CaseInsensitive) == 0) {
      cursorIdx = i;
      break;
    }
  }
  addComboRow(iconsGroup, QStringLiteral("Cursor theme"),
              QStringLiteral("Global pointer style applied live across Hyprland, GTK & Qt"),
              cursorThemes, cursorIdx,
              [be, cursorThemes, curCursor, curCursorSz](int idx) {
                if (idx >= 0 && idx < static_cast<int>(cursorThemes.size())) {
                  *curCursor = cursorThemes[static_cast<std::size_t>(idx)];
                  be->applyGlobalCursor(*curCursor, *curCursorSz);
                }
              });

  const std::vector<int> cursorSizes = {20, 24, 28, 32, 36, 48};
  const std::vector<QString> cursorSizeLabels = {
      QStringLiteral("20 px"), QStringLiteral("24 px"), QStringLiteral("28 px"),
      QStringLiteral("32 px"), QStringLiteral("36 px"), QStringLiteral("48 px"),
  };
  int szIdx = 1;
  int bestDiff = 999;
  for (int i = 0; i < static_cast<int>(cursorSizes.size()); ++i) {
    const int d = std::abs(cursorSizes[static_cast<std::size_t>(i)] - *curCursorSz);
    if (d < bestDiff) {
      bestDiff = d;
      szIdx = i;
    }
  }
  addComboRow(iconsGroup, QStringLiteral("Cursor size"),
              QStringLiteral("Pointer size in logical pixels"),
              cursorSizeLabels, szIdx,
              [be, cursorSizes, curCursor, curCursorSz](int idx) {
                if (idx >= 0 && idx < static_cast<int>(cursorSizes.size())) {
                  *curCursorSz = cursorSizes[static_cast<std::size_t>(idx)];
                  be->applyGlobalCursor(*curCursor, *curCursorSz);
                }
              });

  // Group 5: Surfaces & Accessibility
  auto* surfaceGroup = makeGroup(root, QStringLiteral("Surfaces & Motion"));
  const bool glassOn = be->getBool(QStringLiteral("glass"), QStringLiteral("enabled"), true);
  const int initialOpacityPct = static_cast<int>(std::lround(
      be->getDouble(QStringLiteral("glass"), QStringLiteral("opacity"), 0.42) * 100.0));

  auto opacityPtr = std::make_shared<SliderRow*>(nullptr);
  auto* glassSw = addSwitchRow(surfaceGroup, QStringLiteral("Translucent surfaces"),
                               QStringLiteral("Enable frosted translucency on the top bar and dock"),
                               glassOn,
                               [be, opacityPtr](bool on) {
                                 be->set(QStringLiteral("glass"), QStringLiteral("enabled"), on);
                                 if (*opacityPtr) {
                                   (*opacityPtr)->setEnabled(on);
                                   (*opacityPtr)->slider()->setEnabled(on);
                                 }
                               });
  auto* opacityDebounce = new QTimer(ctx.pageScope);
  opacityDebounce->setSingleShot(true);
  opacityDebounce->setInterval(120);
  auto pendingOpacity = std::make_shared<double>(initialOpacityPct / 100.0);
  auto opacityDirty = std::make_shared<bool>(false);
  QObject::connect(opacityDebounce, &QTimer::timeout, ctx.pageScope, [be, pendingOpacity, opacityDirty]() {
    if (!*opacityDirty) return;
    *opacityDirty = false;
    be->set(QStringLiteral("glass"), QStringLiteral("opacity"), *pendingOpacity);
  });
  QObject::connect(ctx.pageScope, &QObject::destroyed, be, [be, pendingOpacity, opacityDirty]() {
    if (*opacityDirty) {
      *opacityDirty = false;
      be->set(QStringLiteral("glass"), QStringLiteral("opacity"), *pendingOpacity);
    }
  });
  *opacityPtr = addNativeSliderRow(
      surfaceGroup, QStringLiteral("Surface opacity"), {},
      15, 90, 5, std::clamp(initialOpacityPct, 15, 90), QStringLiteral("%"), 0,
      [opacityDebounce, pendingOpacity, opacityDirty](double v) {
        *pendingOpacity = std::round(v) / 100.0;
        *opacityDirty = true;
        opacityDebounce->start();
      },
      IconId::None, glassOn);

  auto* hcSw = addSwitchRow(surfaceGroup, QStringLiteral("High contrast"),
                            QStringLiteral("Maximum contrast neutrals with crisp high-visibility borders"),
                            be->getBool(QStringLiteral("appearance"), QStringLiteral("highContrast"), false),
                            [be](bool on) { be->set(QStringLiteral("appearance"), QStringLiteral("highContrast"), on); },
                            IconId::Contrast);
  auto* rmSw = addSwitchRow(surfaceGroup, QStringLiteral("Reduce motion"),
                            QStringLiteral("Minimize window and control transition animations"),
                            be->getBool(QStringLiteral("appearance"), QStringLiteral("reduceMotion"), false),
                            [be](bool on) {
                              be->set(QStringLiteral("appearance"), QStringLiteral("reduceMotion"), on);
                              Theme::instance().setReduceMotion(on);
                            });

  QObject::connect(be, &SettingsBackend::keyChanged, ctx.pageScope,
                   [glassSw, opacityPtr, hcSw, rmSw](const QString& sec, const QString& key, const QVariant& val) {
                     if (sec == QLatin1String("glass") && key == QLatin1String("enabled")) {
                       const bool on = val.toBool();
                       glassSw->setChecked(on);
                       if (*opacityPtr) {
                         (*opacityPtr)->setEnabled(on);
                         (*opacityPtr)->slider()->setEnabled(on);
                       }
                     } else if (sec == QLatin1String("glass") && key == QLatin1String("opacity") && *opacityPtr) {
                       (*opacityPtr)->setValue(std::clamp(static_cast<int>(std::lround(val.toDouble() * 100.0)), 15, 90));
                     } else if ((sec == QLatin1String("appearance") || sec == QLatin1String("bar")) && key == QLatin1String("highContrast")) {
                       hcSw->setChecked(val.toBool());
                     } else if ((sec == QLatin1String("appearance") || sec == QLatin1String("bar")) && key == QLatin1String("reduceMotion")) {
                       rmSw->setChecked(val.toBool());
                     }
                   });
}

// Wallpaper Page
void buildWallpaperPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;

  auto activeWpPtr = std::make_shared<QString>(be->getString(QStringLiteral("bar"), QStringLiteral("wallpaperPath")));
  auto captionFor = [](const QString& path) {
    return path.isEmpty() ? QStringLiteral("No wallpaper selected") : QFileInfo(path).completeBaseName();
  };

  // Hero Card: full-width preview (native Card)
  auto* heroImg = new WallpaperHeroItem();
  {
    QImage src;
    if (!activeWpPtr->isEmpty() && be->tryGetWallpaperThumb(*activeWpPtr, src, 800) && !src.isNull()) {
      heroImg->setContent(src, captionFor(*activeWpPtr));
    } else {
      heroImg->setContent(QImage(), captionFor(*activeWpPtr));
      if (!activeWpPtr->isEmpty()) be->requestWallpaperThumb(*activeWpPtr, 800, /*priority=*/true);
    }
  }
  makeContentCard(root, heroImg);

  // Wallpaper appearance group
  auto* toneGroup = makeGroup(root);
  const std::vector<QString> toneLabels = {
      QStringLiteral("Automatic"), QStringLiteral("Light"), QStringLiteral("Dark"), QStringLiteral("Dynamic"),
  };
  const std::vector<QString> toneKeys = {
      QStringLiteral("auto"), QStringLiteral("light"), QStringLiteral("dark"), QStringLiteral("dynamic"),
  };
  const QString curTone = be->getString(QStringLiteral("bar"), QStringLiteral("wallpaperAppearance"), QStringLiteral("auto"));
  int toneIdx = 0;
  for (int i = 0; i < static_cast<int>(toneKeys.size()); ++i) {
    if (toneKeys[static_cast<std::size_t>(i)] == curTone) toneIdx = i;
  }
  addComboRow(toneGroup, QStringLiteral("Wallpaper appearance"),
              QStringLiteral("Match wallpaper tone to light or dark appearance"),
              toneLabels, toneIdx,
              [be, toneKeys](int i) {
                if (i >= 0 && i < static_cast<int>(toneKeys.size())) {
                  be->setWallpaperAppearance(toneKeys[static_cast<std::size_t>(i)]);
                }
              },
              IconId::Wallpaper);

  // Pictures Section with Refresh button in headerSuffix & virtualized VirtualGrid
  auto* refreshBtn = makeActionButton(QStringLiteral("Refresh"), ButtonVariant::Utility,
                                      [be]() { be->scanWallpapersAsync(); }, Tokens::ControlSize::Sm);
  auto* galGroup = makeGroup(root, QStringLiteral("Pictures"), refreshBtn);

  auto* galSlot = new FlexItem(FlexDirection::Column);
  galGroup->addRow(galSlot);

  auto* galEmpty = new StatusPage();
  galEmpty->setCompact(true);
  galEmpty->setIcon(IconId::Wallpaper, ColorRole::TextMuted);
  galEmpty->setTitle(QStringLiteral("No Wallpapers Found"));
  galEmpty->setDescription(QStringLiteral("Add images to ~/Pictures/Wallpapers and click Refresh."));
  galEmpty->setVisibleInLayout(false);
  galSlot->addChild(galEmpty, 0.0);

  constexpr qreal kTileW = 196.0;
  constexpr qreal kTileH = 126.0;
  auto* galGrid = new VirtualGrid();
  galGrid->setCellSize(kTileW, kTileH);
  galGrid->setSpacing(Tokens::Space::Sm);
  galGrid->setPadding(Tokens::Space::Md);
  galGrid->setOverscanRows(2);
  galGrid->setImplicitHeight(280.0);
  galGrid->setHeight(280.0);
  galGrid->setVisible(false);
  galSlot->addChild(galGrid, 0.0);

  struct WallpaperTileCell final : VirtualRow {
    FlexItem* ring = nullptr;
    WallpaperTileItem* view = nullptr;
    SettingsBackend* backend = nullptr;
    std::shared_ptr<QString> activeWp;
    std::function<void(const QString&)> onPick;

    QQuickItem* rootItem() const noexcept override { return ring; }

    void bind(int index) override {
      boundIndex = index;
      const auto& wps = backend->wallpapers();
      if (index < 0 || index >= static_cast<int>(wps.size())) return;
      const auto& wp = wps[static_cast<std::size_t>(index)];
      const bool sel = (wp.path == *activeWp);
      ring->setBorder(sel ? ColorRole::Accent : ColorRole::Transparent, Tokens::Border::Ring);
      QImage thumb;
      if (backend->tryGetWallpaperThumb(wp.path, thumb) && !thumb.isNull()) {
        view->setContent(thumb, sel);
      } else {
        view->setContent(QImage(), sel);
        backend->requestWallpaperThumb(wp.path, 480);
      }
    }
  };

  auto updateAllTileVisuals = [be, galGrid, activeWpPtr, heroImg, captionFor]() {
    QImage heroSrc;
    be->tryGetWallpaperThumb(*activeWpPtr, heroSrc, 800);
    heroImg->setContent(heroSrc, captionFor(*activeWpPtr));
    be->requestWallpaperThumb(*activeWpPtr, 800, /*priority=*/true);
    galGrid->refreshVisible();
  };

  auto userPickedPtr = std::make_shared<bool>(false);
  galGrid->setCellFactory([be, activeWpPtr, userPickedPtr, updateAllTileVisuals](QQuickItem* parent) -> std::unique_ptr<VirtualRow> {
    auto cell = std::make_unique<WallpaperTileCell>();
    cell->backend = be;
    cell->activeWp = activeWpPtr;
    cell->onPick = [be, activeWpPtr, userPickedPtr, updateAllTileVisuals](const QString& path) {
      *userPickedPtr = true;
      *activeWpPtr = path;
      be->applyWallpaper(path);
      updateAllTileVisuals();
    };

    cell->ring = new FlexItem(FlexDirection::Row, parent);
    cell->ring->setPadding(Tokens::Space::Xs, Tokens::Space::Xs);
    cell->ring->setBackground(ColorRole::Transparent, Tokens::Radius::Card);
    cell->ring->setBorder(ColorRole::Transparent, Tokens::Border::Ring);

    cell->view = new WallpaperTileItem();
    cell->ring->addChild(cell->view, 1.0);

    WallpaperTileCell* raw = cell.get();
    cell->ring->setOnClick([raw]() {
      const auto& wps = raw->backend->wallpapers();
      if (raw->boundIndex < 0 || raw->boundIndex >= static_cast<int>(wps.size())) return;
      if (raw->onPick) raw->onPick(wps[static_cast<std::size_t>(raw->boundIndex)].path);
    });
    return cell;
  });

  auto rebuildGallery = [be, galSlot, galGroup, galGrid, galEmpty, win = ctx.win]() {
    const int count = static_cast<int>(std::min<std::size_t>(be->wallpapers().size(), 64));
    if (count == 0) {
      galGrid->setCount(0);
      galGrid->setVisible(false);
      galEmpty->setVisibleInLayout(true);
    } else {
      galEmpty->setVisibleInLayout(false);
      const int cols = (galGrid->width() > kTileW) ? std::max(1, galGrid->columns()) : 3;
      const int rows = (count + cols - 1) / cols;
      const qreal idealH = std::min<qreal>(
          440.0, Tokens::Space::Md * 2.0 + rows * kTileH + std::max(0, rows - 1) * Tokens::Space::Sm);
      galGrid->setImplicitHeight(idealH);
      galGrid->setHeight(idealH);
      galGrid->setVisible(true);
      galGrid->setCount(count);
      galGrid->refreshVisible();
    }
    galSlot->markLayoutDirty();
    galGroup->markLayoutDirty();
    if (win) win->relayoutIfDirty(false);
  };

  QObject::connect(be, &SettingsBackend::storeChanged, ctx.pageScope,
                   [be, activeWpPtr, updateAllTileVisuals]() {
                     const QString live = be->getString(QStringLiteral("bar"), QStringLiteral("wallpaperPath"));
                     if (!live.isEmpty() && live != *activeWpPtr) {
                       *activeWpPtr = live;
                       updateAllTileVisuals();
                     }
                   });
  QObject::connect(be, &SettingsBackend::activeDesktopWallpaperReady, ctx.pageScope,
                   [activeWpPtr, userPickedPtr, updateAllTileVisuals](const QString& livePath) {
                     if (*userPickedPtr || livePath.isEmpty() || livePath == *activeWpPtr) return;
                     *activeWpPtr = livePath;
                     updateAllTileVisuals();
                   });
  QObject::connect(be, &SettingsBackend::wallpapersReady, ctx.pageScope, rebuildGallery);
  QObject::connect(be, &SettingsBackend::wallpaperThumbReady, ctx.pageScope,
                   [be, galGrid, heroImg, activeWpPtr, captionFor](const QString& p) {
                     if (p == *activeWpPtr) {
                       QImage hi;
                       if (be->tryGetWallpaperThumb(p, hi, 800) && !hi.isNull()) {
                         heroImg->setContent(hi, captionFor(*activeWpPtr));
                       }
                     }
                     galGrid->refreshVisible();
                   });
  if (!be->wallpapers().empty()) rebuildGallery();
  be->scanWallpapersAsync();
  be->queryActiveDesktopWallpaperAsync();
}

// Desktop & Dock Page
void buildDockPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Dock Appearance"));
  addSwitchRow(g1, QStringLiteral("Show Dock"),
               QStringLiteral("Display the application dock along the bottom edge"),
               be->getBool(QStringLiteral("dock"), QStringLiteral("dockEnabled"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("dockEnabled"), on); },
               IconId::Dock);
  addNativeSliderRow(
      g1, QStringLiteral("Icon size"), {}, 32, 84, 2,
      be->getInt(QStringLiteral("dock"), QStringLiteral("iconSize"), 52), QStringLiteral(" px"), 0,
      [be](double v) { be->set(QStringLiteral("dock"), QStringLiteral("iconSize"), static_cast<int>(std::lround(v))); });
  addSwitchRow(g1, QStringLiteral("Magnification"),
               QStringLiteral("Enlarge hovered dock icons smoothly"),
               be->getBool(QStringLiteral("dock"), QStringLiteral("magnificationEnabled"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("magnificationEnabled"), on); });
  addNativeSliderRow(
      g1, QStringLiteral("Magnification scale"), {}, 1.1, 2.4, 0.1,
      be->getDouble(QStringLiteral("dock"), QStringLiteral("magnification"), 1.7), QStringLiteral("×"), 1,
      [be](double v) { be->set(QStringLiteral("dock"), QStringLiteral("magnification"), v); });

  const std::vector<QString> hideLabels = {QStringLiteral("Always Show"), QStringLiteral("Smart Dodge"), QStringLiteral("Auto-hide")};
  const std::vector<QString> hideKeys = {QStringLiteral("never"), QStringLiteral("smart"), QStringLiteral("always")};
  const QString curHide = be->getString(QStringLiteral("dock"), QStringLiteral("hideMode"), QStringLiteral("smart"));
  int hideIdx = 1;
  for (int i = 0; i < 3; ++i) {
    if (hideKeys[static_cast<std::size_t>(i)] == curHide) hideIdx = i;
  }
  addComboRow(g1, QStringLiteral("Visibility"), QStringLiteral("When the dock hides behind windows"),
              hideLabels, hideIdx, [be, hideKeys](int i) {
                if (i >= 0 && i < static_cast<int>(hideKeys.size())) {
                  be->set(QStringLiteral("dock"), QStringLiteral("hideMode"), hideKeys[static_cast<std::size_t>(i)]);
                }
              });
  addNativeSliderRow(
      g1, QStringLiteral("Corner radius"), {}, 6, 32, 2,
      be->getInt(QStringLiteral("dock"), QStringLiteral("cornerRadius"), 26), QStringLiteral(" px"), 0,
      [be](double v) { be->set(QStringLiteral("dock"), QStringLiteral("cornerRadius"), static_cast<int>(std::lround(v))); });

  auto* g2 = makeGroup(root, QStringLiteral("Indicators & Behavior"));
  addSwitchRow(g2, QStringLiteral("Running indicators"),
               QStringLiteral("Show a subtle dot beneath open applications"),
               be->getBool(QStringLiteral("dock"), QStringLiteral("showIndicators"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("showIndicators"), on); });
  addSwitchRow(g2, QStringLiteral("Window previews"),
               QStringLiteral("Show live window previews when hovering running apps"),
               be->getBool(QStringLiteral("dock"), QStringLiteral("showThumbs"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("showThumbs"), on); });
  addSwitchRow(g2, QStringLiteral("Hover labels"), {},
               be->getBool(QStringLiteral("dock"), QStringLiteral("showLabels"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("showLabels"), on); });
  addSwitchRow(g2, QStringLiteral("Animate opening applications"), {},
               be->getBool(QStringLiteral("dock"), QStringLiteral("bounceOnLaunch"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("bounceOnLaunch"), on); });
  addSwitchRow(g2, QStringLiteral("Show Trash in Dock"), {},
               be->getBool(QStringLiteral("dock"), QStringLiteral("showTrash"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("showTrash"), on); });

  auto* g3 = makeGroup(root, QStringLiteral("Desktop & Windows"));
  addSwitchRow(g3, QStringLiteral("Show desktop icons"), {},
               be->getBool(QStringLiteral("dock"), QStringLiteral("desktopIcons"), true),
               [be](bool on) { be->set(QStringLiteral("dock"), QStringLiteral("desktopIcons"), on); });
  addSwitchRow(g3, QStringLiteral("Center new windows"),
               QStringLiteral("Open floating windows centered on the active display"),
               be->getBool(QStringLiteral("system"), QStringLiteral("centerNewWindows"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("centerNewWindows"), on); });
  addNavRow(g3, QStringLiteral("Pinned Dock Apps"),
            QStringLiteral("Manage applications and folders kept in the Dock"), {},
            IconId::Dock, [nav = ctx.navigate]() { nav(QStringLiteral("dock-apps"), {}); });
}

void buildDockAppsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  const QStringList folders = be->getStringList(QStringLiteral("dock"), QStringLiteral("pinnedFolders"));
  if (folders.isEmpty()) {
    makeStatusCard(root, IconId::Folder, QStringLiteral("No pinned folders"),
                   QStringLiteral("Drag folders onto the Dock to pin them for quick access."));
  } else {
    auto* g1 = makeGroup(root, QStringLiteral("Pinned Folders"));
    for (const QString& f : folders) {
      addActionRow(g1, QFileInfo(f).fileName(), f,
                   makeActionButton(QStringLiteral("Remove"), ButtonVariant::Utility, [be, f, rebuild = ctx.rebuildPage]() {
                     QStringList cur = be->getStringList(QStringLiteral("dock"), QStringLiteral("pinnedFolders"));
                     cur.removeAll(f);
                     be->set(QStringLiteral("dock"), QStringLiteral("pinnedFolders"), cur);
                     if (rebuild) rebuild();
                   }, Tokens::ControlSize::Sm),
                   IconId::Folder);
    }
  }

  auto* resetGroup = makeGroup(root);
  addButtonRow(resetGroup, QStringLiteral("Reset Dock Items"), RowTone::Destructive,
               [win = ctx.win, be, rebuild = ctx.rebuildPage]() {
                 showAlertDialog(win, {
                     .icon = IconId::Reset,
                     .heading = QStringLiteral("Reset Dock Settings?"),
                     .body = QStringLiteral("Restore the default Dock layout, pinned folders, and visual preferences."),
                     .responses = {
                         {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
                         {QStringLiteral("reset"), QStringLiteral("Reset Dock"), RowTone::Destructive, true},
                     },
                     .onResponse = [be, rebuild](const QString& id) {
                       if (id == QLatin1String("reset")) {
                         be->reset(QStringLiteral("dock"));
                         if (rebuild) rebuild();
                       }
                     },
                 });
               },
               IconId::Reset);
}

// Menu Bar & Control Centre Pages
void buildMenuBarPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Top Menu Bar"));
  addSwitchRow(g1, QStringLiteral("Show Menu Bar"), {},
               be->getBool(QStringLiteral("bar"), QStringLiteral("barEnabled"), true),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("barEnabled"), on); },
               IconId::Menubar);
  addNativeSliderRow(
      g1, QStringLiteral("Bar height"), {}, 24, 40, 2,
      be->getInt(QStringLiteral("bar"), QStringLiteral("barHeight"), 28), QStringLiteral(" px"), 0,
      [be](double v) { be->set(QStringLiteral("bar"), QStringLiteral("barHeight"), static_cast<int>(std::lround(v))); });
  addSwitchRow(g1, QStringLiteral("24-hour clock"), {},
               be->getBool(QStringLiteral("bar"), QStringLiteral("use24h"), true),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("use24h"), on); });
  addSwitchRow(g1, QStringLiteral("Show date"), {},
               be->getBool(QStringLiteral("bar"), QStringLiteral("showDate"), true),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("showDate"), on); });
  addSwitchRow(g1, QStringLiteral("Show seconds"), {},
               be->getBool(QStringLiteral("bar"), QStringLiteral("showSeconds"), false),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("showSeconds"), on); });
  addSwitchRow(g1, QStringLiteral("Show system tray"), {},
               be->getBool(QStringLiteral("bar"), QStringLiteral("showTray"), true),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("showTray"), on); });
  addNavRow(g1, QStringLiteral("Control Centre"),
            QStringLiteral("Customize quick-toggle tiles and sliders"), {},
            IconId::Sliders, [nav = ctx.navigate]() { nav(QStringLiteral("control-center"), {}); });

  auto* g2 = makeGroup(root, QStringLiteral("Screenshots & Recording"));
  addSwitchRow(g2, QStringLiteral("Save screenshots to disk"), {},
               be->getBool(QStringLiteral("system"), QStringLiteral("screenshotSave"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("screenshotSave"), on); });
  addSwitchRow(g2, QStringLiteral("Copy screenshots to clipboard"), {},
               be->getBool(QStringLiteral("system"), QStringLiteral("screenshotClipboard"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("screenshotClipboard"), on); });
  addSwitchRow(g2, QStringLiteral("Include system audio in recordings"), {},
               be->getBool(QStringLiteral("system"), QStringLiteral("recordAudio"), false),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("recordAudio"), on); });
}

void buildControlCenterPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* group = makeGroup(root, QStringLiteral("Control Centre Modules"));

  struct Mod { const char* id; const char* label; IconId icon; };
  constexpr Mod kMods[] = {
      {"wifi", "Wi-Fi", IconId::Wifi},
      {"bluetooth", "Bluetooth", IconId::Bluetooth},
      {"nowplaying", "Now Playing", IconId::Music},
      {"display", "Display Brightness", IconId::Sun},
      {"sound", "Sound Volume", IconId::Volume},
      {"darkmode", "Dark Mode", IconId::Moon},
      {"nightshift", "Night Shift", IconId::Sun},
      {"focus", "Focus / Do Not Disturb", IconId::BellOff},
      {"keepawake", "Keep Awake", IconId::Zap},
      {"airplane", "Airplane Mode", IconId::Globe},
      {"record", "Screen Recording", IconId::Video},
  };

  QStringList enabled = be->getStringList(QStringLiteral("bar"), QStringLiteral("ccControls"));
  for (const auto& mod : kMods) {
    const QString id = QString::fromLatin1(mod.id);
    addSwitchRow(group, QString::fromLatin1(mod.label), {}, enabled.contains(id),
                 [be, id](bool on) {
                   QStringList cur = be->getStringList(QStringLiteral("bar"), QStringLiteral("ccControls"));
                   if (on && !cur.contains(id)) cur.append(id);
                   else if (!on) cur.removeAll(id);
                   be->set(QStringLiteral("bar"), QStringLiteral("ccControls"), cur);
                 },
                 mod.icon);
  }
}

// Spotlight Page
void buildSpotlightPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Spotlight Search"));
  addSwitchRow(g1, QStringLiteral("Enable Spotlight"),
               QStringLiteral("Global command launcher and instant search overlay"),
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightEnabled"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightEnabled"), on); },
               IconId::Search);
  addSwitchRow(g1, QStringLiteral("Show in Menu Bar"), {},
               be->getBool(QStringLiteral("bar"), QStringLiteral("showSearch"), true),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("showSearch"), on); });

  auto* g2 = makeGroup(root, QStringLiteral("Search Sources"));
  addSwitchRow(g2, QStringLiteral("Applications"), QStringLiteral("Installed desktop apps and pinned commands"),
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightApps"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightApps"), on); });
  addSwitchRow(g2, QStringLiteral("Files & Folders"), {},
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightFiles"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightFiles"), on); });
  addSwitchRow(g2, QStringLiteral("Open Windows"), {},
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightWindows"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightWindows"), on); });
  addSwitchRow(g2, QStringLiteral("Calculator & Conversions"), {},
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightCalc"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightCalc"), on); });
  addSwitchRow(g2, QStringLiteral("System Actions"),
               QStringLiteral("Lock, sleep, theme toggles, and shell commands"),
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightActions"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightActions"), on); });
  addSwitchRow(g2, QStringLiteral("Web Search"), {},
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("spotlightWeb"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("spotlightWeb"), on); });

  auto* g3 = makeGroup(root, QStringLiteral("Clipboard & Emoji"));
  addSwitchRow(g3, QStringLiteral("Clipboard history"),
               QStringLiteral("Store recent copied text and snippets for quick recall"),
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("clipHistory"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("clipHistory"), on); });
  addSwitchRow(g3, QStringLiteral("Auto-paste on selection"), {},
               be->getBool(QStringLiteral("spotlight"), QStringLiteral("clipAutoPaste"), true),
               [be](bool on) { be->set(QStringLiteral("spotlight"), QStringLiteral("clipAutoPaste"), on); });
  addActionRow(g3, QStringLiteral("Clear recent emoji history"), {},
               makeActionButton(QStringLiteral("Clear"), ButtonVariant::Utility, [be, toast = ctx.showToast]() {
                 be->set(QStringLiteral("spotlight"), QStringLiteral("emojiRecent"), QStringList{});
                 if (toast) toast(QStringLiteral("Recent emoji history cleared"));
               }, Tokens::ControlSize::Sm));
}

} // namespace lerp::settings
