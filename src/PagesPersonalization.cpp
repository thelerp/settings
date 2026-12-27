#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include <lerp/core/ReactiveSettings.hpp>
#include <lerp/kit/UI.hpp>

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QStandardPaths>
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
  auto* mini = new MiniDesktopItem(modeId, selected);
  FlexItem* ring = nullptr;
  Label* lbl = nullptr;

  auto* outer = lerp::kit::ui::VStack()
                    .spacing(Tokens::Space::Sm)
                    .align(FlexAlign::Stretch)
                    .children(
                        lerp::kit::ui::HStack()
                            .fixedHeight(100.0)
                            .padding(Tokens::Space::Xs, Tokens::Space::Xs)
                            .bg(ColorRole::Transparent, Tokens::Radius::Card)
                            .border(selected ? ColorRole::Accent : ColorRole::Transparent, Tokens::Border::Ring)
                            .onClick(std::move(onSelect))
                            .children(lerp::kit::ui::Child(mini, 1.0))
                            .ref(ring),
                        lerp::kit::ui::HStack()
                            .padding(Tokens::Space::None, Tokens::Space::Xs)
                            .children(
                                lerp::kit::ui::Text(label)
                                    .font(Tokens::Type::BodySm, selected ? QFont::Medium : QFont::Normal)
                                    .color(selected ? ColorRole::Text : ColorRole::TextMuted)
                                    .ref(lbl)))
                    .get();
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
  auto& s = be->settings();
  const bool isDark = Theme::instance().isDark();
  const QString rawMode = s.appearance().appearanceMode.get();
  const QString curMode = rawMode.isEmpty() ? (isDark ? QStringLiteral("dark") : QStringLiteral("light")) : rawMode;

  // Card 1: Interface Theme (Dark | Light | System) - native Card, in-place selection update
  auto* modeRow = lerp::kit::ui::HStack().spacing(Tokens::Space::Md).get();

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

  auto* styleGroup = makeGroup(root, QStringLiteral("Accent Color"));
  const QColor activeAccentColor = resolveColor(ColorRole::Accent);

  std::vector<QColor> accentSwatches;
  accentSwatches.reserve(std::size(kAccents));
  for (const auto& acc : kAccents) {
    accentSwatches.emplace_back(accentHexForTheme(acc, isDark));
  }

  ColorRow* colorRow = nullptr;
  colorRow = lerp::kit::ui::ColorRow(QStringLiteral("Accent color"))
                 .icon(IconId::Palette, ColorRole::TextMuted)
                 .subtitle(activeAccentDisplayName(activeAccentColor))
                 .colors(accentSwatches)
                 .selectedIndex(activeAccentIndex(activeAccentColor))
                 .ref(colorRow)
                 .also([&s](ColorRow* cr) {
                   cr->setOnSelected([&s, cr](int idx, const QColor&) {
                     if (idx < 0 || idx >= static_cast<int>(std::size(kAccents))) return;
                     const auto& acc = kAccents[idx];
                     const QString key = QString::fromLatin1(acc.key);
                     const QString hex = accentHexForTheme(acc, Theme::instance().isDark());
                     cr->setSubtitle(QString::fromLatin1(acc.name));
                     if (key == QLatin1String("scarlet")) {
                       s.appearance().accent.set(QString());
                     } else {
                       s.appearance().accent.set(hex);
                     }
                   });
                 })
                 .get();
  *colorRowPtr = colorRow;
  styleGroup->addRow(colorRow);

  QObject::connect(&Theme::instance(), &Theme::changed, ctx.pageScope, [&s, syncThemeCards]() {
    const bool dark = Theme::instance().isDark();
    const QString raw = s.appearance().appearanceMode.get();
    const QString m = raw.isEmpty() ? (dark ? QStringLiteral("dark") : QStringLiteral("light")) : raw;
    syncThemeCards(m, dark);
  });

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

    Chip* scopeChip = nullptr;
    SearchField* search = nullptr;
    auto* list = new VirtualList();
    list->setRowHeight(Tokens::ControlSize::Md);
    list->setSpacing(Tokens::Space::Xxs);
    list->setRowFactory([win, filtered, currentVal, onChosen](QQuickItem* parent) -> std::unique_ptr<VirtualRow> {
      auto r = std::make_unique<FontPickerRow>();
      r->items = filtered;
      r->activeName = currentVal;
      r->onPick = onChosen;
      r->root = lerp::kit::ui::HStack(parent)
                    .padding(Tokens::Space::None, Tokens::Space::Md)
                    .spacing(Tokens::Space::Sm)
                    .align(FlexAlign::Center)
                    .radius(Tokens::Radius::Md)
                    .hover(ColorRole::Surface)
                    .children(
                        lerp::kit::ui::Icon(IconId::Check)
                            .iconSize(Tokens::Type::BodySm)
                            .color(ColorRole::Accent)
                            .visible(false)
                            .ref(r->checkIc),
                        lerp::kit::ui::Text()
                            .fontSize(Tokens::Type::BodySm)
                            .color(ColorRole::Text)
                            .elide(TextElide::Right)
                            .ref(r->nameLbl)
                            .grow(1.0))
                    .get();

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

    constexpr qreal kFontPopWidth = 300.0;
    constexpr qreal kFontPopHeight = 380.0;

    auto* pop = lerp::kit::ui::VStack()
                    .bg(ColorRole::PopoverBg, Tokens::Radius::Card)
                    .padding(Tokens::Space::Md, Tokens::Space::Md)
                    .spacing(Tokens::Space::Sm)
                    .fixedSize(kFontPopWidth, kFontPopHeight)
                    .children(
                        lerp::kit::ui::HStack()
                            .align(FlexAlign::Center)
                            .spacing(Tokens::Space::Sm)
                            .children(
                                lerp::kit::ui::Text(title)
                                    .font(Tokens::Type::BodySm, QFont::DemiBold)
                                    .color(ColorRole::Text)
                                    .grow(1.0),
                                lerp::kit::ui::When(monoDefault && !monoFonts->isEmpty(), [&]() {
                                  return lerp::kit::ui::Chip(QStringLiteral("Mono only"))
                                      .checkable(true)
                                      .checked(true)
                                      .ref(scopeChip);
                                })),
                        lerp::kit::ui::SearchField(QStringLiteral("Search %1 fonts…").arg(filtered->size()))
                            .showNavigation(false)
                            .ref(search),
                        lerp::kit::ui::Child(list, 1.0))
                    .get();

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

    pop->setSize(QSizeF(kFontPopWidth, kFontPopHeight));
    pop->relayout(true);
    const QPointF anchor = anchorItem->mapToScene(QPointF(anchorItem->width() - kFontPopWidth,
                                                          anchorItem->height() + Tokens::Space::Sm));
    const qreal maxX = std::max<qreal>(Tokens::Space::Md, win->width() - kFontPopWidth - Tokens::Space::Md);
    const qreal maxY = std::max<qreal>(Tokens::Space::Md, win->height() - kFontPopHeight - Tokens::Space::Md);
    const qreal cx = std::clamp(anchor.x(), Tokens::Space::Md, maxX);
    const qreal cy = std::clamp(anchor.y(), Tokens::Space::Md, maxY);
    win->showOverlay(pop, QPointF(cx, cy), false);
    if (activeIdx >= 0) list->scrollToIndex(activeIdx);
    search->focusInput();
  };

  auto addFontPickerRow = [fontsGroup, openFontPicker](const QString& label, const QString& desc,
                                                       const std::shared_ptr<QString>& curPtr, bool monoDefault,
                                                       std::function<void(const QString&)> onChosen) {
    Label* valLbl = nullptr;
    auto* pill = lerp::kit::ui::HStack()
                     .bg(ColorRole::Transparent, Tokens::Radius::Md)
                     .hover(ColorRole::HoverOverlay)
                     .padding(Tokens::Space::None, Tokens::Space::Md)
                     .spacing(Tokens::Space::Sm)
                     .align(FlexAlign::Center)
                     .fixedHeight(Tokens::ControlSize::Md)
                     .children(
                         lerp::kit::ui::Text(*curPtr)
                             .fontSize(Tokens::Type::BodySm)
                             .color(ColorRole::Text)
                             .elide(TextElide::Right)
                             .ref(valLbl),
                         lerp::kit::ui::Icon(IconId::ChevD)
                             .iconSize(Tokens::Type::BodySm)
                             .color(ColorRole::TextSecondary))
                     .get();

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

  auto& glass = s.glass();
  auto& app = s.appearance();
  auto* surfaceGroup = makeGroup(root, QStringLiteral("Surfaces & Motion"));
  auto glassEnabled = SettingsCore::bind(glass.enabled, ctx.pageScope);

  surfaceGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Translucent surfaces"))
          .subtitle(QStringLiteral("Enable frosted translucency on the top bar and dock"))
          .bindChecked(glassEnabled)
          .get());

  auto opacityPct = SettingsCore::bindDebounced(glass.opacity, ctx.pageScope).map(
      [](double v) { return std::clamp(std::round(v * 100.0), 15.0, 90.0); },
      [](double v) { return std::round(std::clamp(v, 15.0, 90.0)) / 100.0; });
  surfaceGroup->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Surface opacity"))
          .range(15, 90)
          .step(5)
          .decimals(0)
          .unitSuffix(QStringLiteral("%"))
          .sliderWidth(kNativeSliderWidth)
          .enabled(glassEnabled)
          .bindValue(opacityPct)
          .get());

  surfaceGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("High contrast"))
          .subtitle(QStringLiteral("Maximum contrast neutrals with crisp high-visibility borders"))
          .icon(IconId::Contrast, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(app.highContrast, ctx.pageScope))
          .get());

  surfaceGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Reduce motion"))
          .subtitle(QStringLiteral("Minimize window and control transition animations"))
          .bindChecked(SettingsCore::bind(app.reduceMotion, ctx.pageScope))
          .get());
}

// Wallpaper Page
void buildWallpaperPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& bar = be->settings().bar();

  auto activeWpPtr = std::make_shared<QString>(bar.wallpaperPath.get());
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

  auto* toneGroup = makeGroup(root);
  const std::vector<QString> toneLabels = {
      QStringLiteral("Automatic"), QStringLiteral("Light"), QStringLiteral("Dark"), QStringLiteral("Dynamic"),
  };
  const std::vector<QString> toneKeys = {
      QStringLiteral("auto"), QStringLiteral("light"), QStringLiteral("dark"), QStringLiteral("dynamic"),
  };
  const QString curTone = bar.wallpaperAppearance.get().isEmpty()
                              ? QStringLiteral("auto")
                              : bar.wallpaperAppearance.get();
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

  // Pictures Section with Add Picture, Choose Folder & Refresh buttons in headerSuffix
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  QPointer<QObject> safeScope(ctx.pageScope);

  auto wallpaperChooserStartDir = [safeBe]() {
    if (auto* rawBe = safeBe.data()) {
      const QString customDir = rawBe->settings().bar().wallpaperDir.get().trimmed();
      if (!customDir.isEmpty() && QFileInfo::exists(customDir)) return customDir;
    }
    const QString pics = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    return (!pics.isEmpty() && QFileInfo::exists(pics)) ? pics : QDir::homePath();
  };

  auto* addPicBtn = makeActionButton(QStringLiteral("Add Picture…"), ButtonVariant::Utility, {}, Tokens::ControlSize::Sm);
  auto* chooseDirBtn = makeActionButton(
      QStringLiteral("Choose Folder…"), ButtonVariant::Utility,
      [safeWin, safeBe, wallpaperChooserStartDir, toast = ctx.showToast]() {
        if (!safeWin || !safeBe) return;
        FileChooserSpec spec;
        spec.mode = FileChooserMode::OpenFolder;
        spec.title = QStringLiteral("Choose Wallpaper Folder");
        spec.acceptLabel = QStringLiteral("Select Folder");
        spec.currentFolder = wallpaperChooserStartDir();
        spec.onAccept = [safeBe, toast](const QStringList& paths) {
          auto* rawBe = safeBe.data();
          if (!rawBe || paths.isEmpty()) return;
          const QString dir = QDir::cleanPath(paths.first().trimmed());
          if (dir.isEmpty()) return;
          rawBe->setCustomWallpaperDir(dir);
          const QString base = QFileInfo(dir).fileName();
          if (toast) toast(QStringLiteral("Wallpaper folder set to %1").arg(base.isEmpty() ? dir : base));
        };
        showFileChooser(safeWin, spec);
      },
      Tokens::ControlSize::Sm);
  auto* refreshBtn = makeActionButton(QStringLiteral("Refresh"), ButtonVariant::Utility,
                                      [safeBe]() {
                                        if (safeBe) safeBe->scanWallpapersAsync();
                                      },
                                      Tokens::ControlSize::Sm);
  auto* picHeaderActions = lerp::kit::ui::HStack()
                               .align(FlexAlign::Center)
                               .spacing(Tokens::Space::Xs)
                               .children(lerp::kit::ui::Child(addPicBtn, 0.0),
                                         lerp::kit::ui::Child(chooseDirBtn, 0.0),
                                         lerp::kit::ui::Child(refreshBtn, 0.0))
                               .get();
  auto* galGroup = makeGroup(root, QStringLiteral("Pictures"), picHeaderActions);

  StatusPage* galEmpty = nullptr;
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

  auto* galSlot = lerp::kit::ui::VStack()
                      .children(
                          lerp::kit::ui::StatusPage(QStringLiteral("No Wallpapers Found"),
                                                    QStringLiteral("Add images to ~/Pictures/Wallpapers and click Refresh."))
                              .compact(true)
                              .icon(IconId::Wallpaper, ColorRole::TextMuted)
                              .also([](StatusPage* s) { s->setVisibleInLayout(false); })
                              .ref(galEmpty),
                          lerp::kit::ui::Child(galGrid, 0.0))
                      .get();
  galGroup->addRow(galSlot);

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
  addPicBtn->setOnClick([safeWin, safeBe, safeScope, wallpaperChooserStartDir, activeWpPtr, userPickedPtr, updateAllTileVisuals]() {
    if (!safeWin || !safeBe) return;
    FileChooserSpec spec;
    spec.mode = FileChooserMode::OpenFile;
    spec.title = QStringLiteral("Add Wallpaper Picture");
    spec.acceptLabel = QStringLiteral("Use Wallpaper");
    spec.currentFolder = wallpaperChooserStartDir();
    spec.filters = {
        {QStringLiteral("Images"), {QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"),
                                    QStringLiteral("*.webp"), QStringLiteral("*.avif"), QStringLiteral("*.bmp")}},
        {QStringLiteral("All Files"), {QStringLiteral("*")}},
    };
    spec.onAccept = [safeBe, safeScope, activeWpPtr, userPickedPtr, updateAllTileVisuals](const QStringList& paths) {
      auto* rawBe = safeBe.data();
      if (!rawBe || paths.isEmpty()) return;
      const QString path = paths.first().trimmed();
      if (path.isEmpty()) return;
      rawBe->applyWallpaper(path);
      if (safeScope) {
        *userPickedPtr = true;
        *activeWpPtr = path;
        updateAllTileVisuals();
      }
    };
    showFileChooser(safeWin, spec);
  });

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

    cell->view = new WallpaperTileItem();
    cell->ring = lerp::kit::ui::HStack(parent)
                     .padding(Tokens::Space::Xs, Tokens::Space::Xs)
                     .bg(ColorRole::Transparent, Tokens::Radius::Card)
                     .border(ColorRole::Transparent, Tokens::Border::Ring)
                     .children(lerp::kit::ui::Child(cell->view, 1.0))
                     .get();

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

  bar.wallpaperPath.observe(ctx.pageScope,
                            [activeWpPtr, updateAllTileVisuals](const QString& live) {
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
  auto& s = ctx.backend->settings();
  auto& dock = s.dock();

  // Desktop Layout Presets & Live Panel Configuration (driven by lerp-shell PanelLayoutStore)
  auto* gPresets = makeGroup(
      root, QStringLiteral("Desktop Layout Presets"), nullptr,
      QStringLiteral("Switch between saved desktop layouts without restarting the shell."));
  gPresets->setVisible(false);
  auto* gPanels = makeGroup(
      root, QStringLiteral("Active Panels"), nullptr,
      QStringLiteral("Configure panel position, visibility, floating style, and thickness live."));

  auto refreshLayout = std::make_shared<std::function<void()>>();
  std::weak_ptr<std::function<void()>> weakRefresh = refreshLayout;
  QPointer<PreferencesGroup> presetsPtr(gPresets);
  QPointer<PreferencesGroup> panelsPtr(gPanels);
  QPointer<QObject> scopePtr(ctx.pageScope);
  SettingsBackend* backend = ctx.backend;

  auto triggerRefresh = [weakRefresh]() {
    if (auto fn = weakRefresh.lock()) (*fn)();
  };

  auto patchPanel = [scopePtr, backend, triggerRefresh](const QString& pid, const QString& key, const QString& val,
                                                        bool refreshAfter = true) {
    if (!scopePtr) return;
    SettingsBackend::shellIpcAsync(
        scopePtr.data(),
        {QStringLiteral("panel"), QStringLiteral("set"), pid, key, val},
        [scopePtr, backend, triggerRefresh, refreshAfter](ShellIpcStatus setSt, const QString&) {
          if (!scopePtr) return;
          if (setSt == ShellIpcStatus::Ok) {
            if (refreshAfter) triggerRefresh();
          } else {
            emit backend->toastMessage(QStringLiteral("Could not update panel configuration"));
          }
        });
  };

  *refreshLayout = [presetsPtr, panelsPtr, scopePtr, backend, triggerRefresh, patchPanel]() {
    if (!scopePtr || !presetsPtr || !panelsPtr) return;

    SettingsBackend::shellIpcAsync(
        scopePtr.data(), {QStringLiteral("preset"), QStringLiteral("list")},
        [presetsPtr, scopePtr, backend, triggerRefresh](ShellIpcStatus st, const QString& data) {
          if (!scopePtr || !presetsPtr) return;
          presetsPtr->clearRows();
          if (st != ShellIpcStatus::Ok) {
            presetsPtr->setVisible(false);
            return;
          }
          const QJsonArray arr = QJsonDocument::fromJson(data.toUtf8()).array();
          presetsPtr->setVisible(arr.size() > 1);
          if (arr.size() <= 1) return;

          for (const QJsonValue& val : arr) {
            const QJsonObject obj = val.toObject();
            const QString id = obj.value(QStringLiteral("id")).toString();
            const QString name = obj.value(QStringLiteral("name")).toString(id);
            const QString desc = obj.value(QStringLiteral("description")).toString();
            const bool active = obj.value(QStringLiteral("active")).toBool();

            auto* btn = lerp::kit::ui::Button(active ? QStringLiteral("Active") : QStringLiteral("Apply"))
                            .variant(active ? ButtonVariant::Primary : ButtonVariant::Secondary)
                            .enabled(!active)
                            .onClick([scopePtr, backend, id, name, triggerRefresh]() {
                              if (!scopePtr) return;
                              SettingsBackend::shellIpcAsync(
                                  scopePtr.data(), {QStringLiteral("preset"), QStringLiteral("apply"), id},
                                  [scopePtr, backend, name, triggerRefresh](ShellIpcStatus applySt, const QString&) {
                                    if (!scopePtr) return;
                                    if (applySt == ShellIpcStatus::Ok) {
                                      emit backend->toastMessage(QStringLiteral("Applied %1 layout").arg(name));
                                      triggerRefresh();
                                    } else {
                                      emit backend->toastMessage(QStringLiteral("Failed to apply layout preset"));
                                    }
                                  });
                            })
                            .get();

            presetsPtr->addRow(
                lerp::kit::ui::ActionRow(name)
                    .subtitle(desc)
                    .icon(IconId::Grid, active ? ColorRole::Accent : ColorRole::TextMuted)
                    .suffix(btn)
                    .get());
          }
        });

    SettingsBackend::shellIpcAsync(
        scopePtr.data(), {QStringLiteral("panel"), QStringLiteral("list")},
        [panelsPtr, scopePtr, backend, triggerRefresh, patchPanel](ShellIpcStatus st, const QString& data) {
          if (!scopePtr || !panelsPtr) return;
          panelsPtr->clearRows();
          if (st != ShellIpcStatus::Ok) {
            panelsPtr->addRow(
                lerp::kit::ui::ActionRow(QStringLiteral("Shell layout service unavailable"))
                    .subtitle(QStringLiteral("Start lerp-shell to configure panels live"))
                    .get());
            return;
          }

          const QJsonArray arr = QJsonDocument::fromJson(data.toUtf8()).array();
          const std::vector<QString> edgeLabels = {QStringLiteral("Top"), QStringLiteral("Bottom"),
                                                   QStringLiteral("Left"), QStringLiteral("Right")};
          const QStringList edgeKeys = {QStringLiteral("top"), QStringLiteral("bottom"),
                                        QStringLiteral("left"), QStringLiteral("right")};
          const std::vector<QString> visLabels = {QStringLiteral("Always Visible"), QStringLiteral("Auto Hide"),
                                                  QStringLiteral("Dodge Windows"), QStringLiteral("Windows Go Below")};
          const QStringList visKeys = {QStringLiteral("always-visible"), QStringLiteral("auto-hide"),
                                       QStringLiteral("dodge-windows"), QStringLiteral("windows-go-below")};

          for (const QJsonValue& val : arr) {
            const QJsonObject p = val.toObject();
            const bool isDock = p.value(QStringLiteral("usesDock")).toBool();
            const QString pid = p.value(QStringLiteral("id")).toString();
            const bool enabled = p.value(QStringLiteral("enabled")).toBool(true);
            const QString edge = p.value(QStringLiteral("edge")).toString(QStringLiteral("top"));
            const QString vis = p.value(QStringLiteral("visibility")).toString(QStringLiteral("always-visible"));
            const bool floating = p.value(QStringLiteral("floating")).toBool();
            const int thick = p.value(QStringLiteral("thicknessPx")).toInt(isDock ? 69 : 28);
            const int cornerRad = p.value(QStringLiteral("cornerRadiusPx")).toInt(isDock ? 18 : 0);
            const int edgeIdx = std::max(0, static_cast<int>(edgeKeys.indexOf(edge)));
            const int visIdx = std::max(0, static_cast<int>(visKeys.indexOf(vis)));

            const int dockIconPx = std::clamp(thick - 17, 24, 96);
            const QString sub = isDock
                ? QStringLiteral("%1 · %2 px icons · %3")
                      .arg(edgeLabels[static_cast<std::size_t>(edgeIdx)])
                      .arg(dockIconPx)
                      .arg(visLabels[static_cast<std::size_t>(visIdx)])
                : QStringLiteral("%1 · %2 px · %3 · %4")
                      .arg(edgeLabels[static_cast<std::size_t>(edgeIdx)])
                      .arg(thick)
                      .arg(floating ? QStringLiteral("Floating") : QStringLiteral("Flush"))
                      .arg(visLabels[static_cast<std::size_t>(visIdx)]);

            auto* exp = lerp::kit::ui::ExpanderRow(pid)
                            .subtitle(sub)
                            .icon(IconId::Dock, enabled ? ColorRole::Accent : ColorRole::TextMuted)
                            .get();

            exp->addRow(lerp::kit::ui::SwitchRow(QStringLiteral("Enabled"))
                            .checked(enabled)
                            .onToggled([pid, patchPanel](bool on) {
                              patchPanel(pid, QStringLiteral("enabled"), on ? QStringLiteral("true") : QStringLiteral("false"));
                            })
                            .get());

            exp->addRow(lerp::kit::ui::ComboRow(QStringLiteral("Screen Edge"))
                            .options(edgeLabels)
                            .selectedIndex(edgeIdx)
                            .onChanged([pid, edgeKeys, patchPanel](int i) {
                              if (i < 0 || i >= edgeKeys.size()) return;
                              patchPanel(pid, QStringLiteral("edge"), edgeKeys[i]);
                            })
                            .get());

            exp->addRow(lerp::kit::ui::ComboRow(QStringLiteral("Visibility"))
                            .options(visLabels)
                            .selectedIndex(visIdx)
                            .onChanged([pid, visKeys, patchPanel](int i) {
                              if (i < 0 || i >= visKeys.size()) return;
                              patchPanel(pid, QStringLiteral("visibility"), visKeys[i]);
                            })
                            .get());

            if (isDock) {
              exp->addRow(lerp::kit::ui::SliderRow(QStringLiteral("Icon size"))
                              .range(32, 84)
                              .step(2)
                              .decimals(0)
                              .unitSuffix(QStringLiteral(" px"))
                              .sliderWidth(kNativeSliderWidth)
                              .value(static_cast<qreal>(dockIconPx))
                              .onValueChanged([pid, patchPanel](qreal v) {
                                const int nextThick = std::clamp(static_cast<int>(std::lround(v)), 24, 96) + 17;
                                patchPanel(pid, QStringLiteral("thicknessPx"), QString::number(nextThick), false);
                              })
                              .get());
              exp->addRow(lerp::kit::ui::SliderRow(QStringLiteral("Corner radius"))
                              .range(6, 32)
                              .step(2)
                              .decimals(0)
                              .unitSuffix(QStringLiteral(" px"))
                              .sliderWidth(kNativeSliderWidth)
                              .value(static_cast<qreal>(cornerRad))
                              .onValueChanged([pid, patchPanel](qreal v) {
                                patchPanel(pid, QStringLiteral("cornerRadiusPx"),
                                           QString::number(static_cast<int>(std::lround(v))), false);
                              })
                              .get());
            } else {
              exp->addRow(lerp::kit::ui::SwitchRow(QStringLiteral("Floating"))
                              .checked(floating)
                              .onToggled([pid, patchPanel](bool on) {
                                patchPanel(pid, QStringLiteral("floating"), on ? QStringLiteral("true") : QStringLiteral("false"));
                              })
                              .get());

              exp->addRow(lerp::kit::ui::SliderRow(QStringLiteral("Thickness"))
                              .range(24, 64)
                              .step(2)
                              .decimals(0)
                              .unitSuffix(QStringLiteral(" px"))
                              .sliderWidth(kNativeSliderWidth)
                              .value(static_cast<qreal>(thick))
                              .onValueChanged([pid, patchPanel](qreal v) {
                                patchPanel(pid, QStringLiteral("thicknessPx"),
                                           QString::number(static_cast<int>(std::lround(v))), false);
                              })
                              .get());
            }

            panelsPtr->addRow(exp);
          }

          auto* resetBtn = lerp::kit::ui::Button(QStringLiteral("Reset"))
                               .variant(ButtonVariant::Secondary)
                               .onClick([scopePtr, backend, triggerRefresh]() {
                                 if (!scopePtr) return;
                                 SettingsBackend::shellIpcAsync(
                                     scopePtr.data(), {QStringLiteral("layout"), QStringLiteral("reset")},
                                     [scopePtr, backend, triggerRefresh](ShellIpcStatus rstSt, const QString&) {
                                       if (!scopePtr) return;
                                       if (rstSt == ShellIpcStatus::Ok) {
                                         emit backend->toastMessage(QStringLiteral("Reset desktop layout to Lerp Default"));
                                         triggerRefresh();
                                       }
                                     });
                               })
                               .get();
          panelsPtr->addRow(
              lerp::kit::ui::ActionRow(QStringLiteral("Reset Desktop Layout"))
                  .subtitle(QStringLiteral("Restore the default top bar and floating dock"))
                  .suffix(resetBtn)
                  .get());
        });
  };
  // Keep refreshLayout alive for the lifetime of ctx.pageScope.
  QObject::connect(ctx.pageScope, &QObject::destroyed, ctx.pageScope, [refreshLayout]() {});
  (*refreshLayout)();

  auto* g1 = makeGroup(root, QStringLiteral("Dock Magnification"));
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Magnification"))
          .subtitle(QStringLiteral("Enlarge hovered dock icons smoothly"))
          .bindChecked(SettingsCore::bind(dock.magnificationEnabled, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Magnification scale"))
          .range(1.1, 2.4)
          .step(0.1)
          .decimals(1)
          .unitSuffix(QStringLiteral("×"))
          .sliderWidth(kNativeSliderWidth)
          .bindValue(SettingsCore::bindDebounced(dock.magnification, ctx.pageScope))
          .get());

  auto* g2 = makeGroup(root, QStringLiteral("Indicators & Behavior"));
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Running indicators"))
          .subtitle(QStringLiteral("Show a subtle dot beneath open applications"))
          .bindChecked(SettingsCore::bind(dock.showIndicators, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Window previews"))
          .subtitle(QStringLiteral("Show live window previews when hovering running apps"))
          .bindChecked(SettingsCore::bind(dock.showThumbs, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Hover labels"))
          .bindChecked(SettingsCore::bind(dock.showLabels, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Animate opening applications"))
          .bindChecked(SettingsCore::bind(dock.bounceOnLaunch, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Trash in Dock"))
          .bindChecked(SettingsCore::bind(dock.showTrash, ctx.pageScope))
          .get());

  auto* g3 = makeGroup(root, QStringLiteral("Desktop & Windows"));
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show desktop icons"))
          .bindChecked(SettingsCore::bind(dock.desktopIcons, ctx.pageScope))
          .get());
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Center new windows"))
          .subtitle(QStringLiteral("Open floating windows centered on the active display"))
          .bindChecked(SettingsCore::bind(s.system().centerNewWindows, ctx.pageScope))
          .get());
  addNavRow(g3, QStringLiteral("Pinned Dock Apps"),
            QStringLiteral("Manage applications and folders kept in the Dock"), {},
            IconId::Dock, [nav = ctx.navigate]() { nav(QStringLiteral("dock-apps"), {}); });
}

void buildDockAppsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& pinnedFolders = be->settings().dock().pinnedFolders;
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  QPointer<QObject> safeScope(ctx.pageScope);

  const auto installed = be->installedApps();
  auto appCatalog = std::make_shared<std::vector<InstalledAppInfo>>(installed);
  auto appNameById = std::make_shared<QHash<QString, QString>>();
  for (const auto& app : installed) {
    const QString lowId = app.desktopId.toLower();
    appNameById->insert(lowId, app.name);
    const QString stem = stripDesktopSuffix(lowId);
    if (stem != lowId) {
      appNameById->insert(stem, app.name);
    }
  }

  auto resolveAppName = [appNameById](const QString& rawId) {
    const QString low = rawId.trimmed().toLower();
    if (auto it = appNameById->constFind(low); it != appNameById->constEnd()) return it.value();
    const QString stemLow = stripDesktopSuffix(low);
    if (stemLow != low) {
      if (auto it = appNameById->constFind(stemLow); it != appNameById->constEnd()) return it.value();
    }
    const QString fallback = stripDesktopSuffix(rawId);
    return fallback.isEmpty() ? rawId : fallback;
  };

  auto rebuildApps = std::make_shared<std::function<void()>>();

  auto openPinAppModal = [safeWin, safeBe, safeScope, appCatalog, rebuildApps, toast = ctx.showToast]() {
    auto* winPtr = safeWin.data();
    auto* rawBe = safeBe.data();
    if (!winPtr || !rawBe) return;
    const QStringList currentPinned = rawBe->pinnedDockApps();

    QVector<SearchablePickerItem> items;
    items.reserve(static_cast<qsizetype>(appCatalog->size()));
    for (const auto& app : *appCatalog) {
      const QString stem = stripDesktopSuffix(app.desktopId);
      const bool pinned = currentPinned.contains(app.desktopId, Qt::CaseInsensitive) ||
                          currentPinned.contains(stem, Qt::CaseInsensitive);
      items.push_back({
          .id = app.desktopId,
          .title = app.name,
          .subtitle = app.comment.isEmpty() ? app.desktopId : app.comment,
          .searchText = app.desktopId,
          .active = pinned,
      });
    }

    showSearchablePickerModal(winPtr, {
        .title = QStringLiteral("Pin Application"),
        .placeholder = QStringLiteral("Search installed applications…"),
        .emptyText = QStringLiteral("No matching applications"),
        .activeTag = QStringLiteral("Pinned"),
        .items = std::move(items),
        .onPick = [safeBe, safeScope, rebuildApps, toast](const SearchablePickerItem& picked) {
          auto* b = safeBe.data();
          if (!b) return;
          QStringList cur = b->pinnedDockApps();
          const QString stem = stripDesktopSuffix(picked.id);
          if (cur.contains(picked.id, Qt::CaseInsensitive) ||
              cur.contains(stem, Qt::CaseInsensitive)) {
            if (toast) toast(QStringLiteral("%1 is already pinned").arg(picked.title));
            return;
          }
          cur.append(picked.id);
          if (!b->setPinnedDockApps(cur)) {
            if (toast) toast(QStringLiteral("Failed to pin %1 to the Dock").arg(picked.title));
            return;
          }
          if (safeScope) QTimer::singleShot(0, safeScope, [rebuildApps]() { (*rebuildApps)(); });
        },
    });
  };

  auto* pinAppBtn = makeActionButton(QStringLiteral("+ Pin Application…"), ButtonVariant::Utility,
                                     openPinAppModal, Tokens::ControlSize::Sm);
  auto* appsGroup = makeGroup(root, QStringLiteral("Pinned Applications"), pinAppBtn);
  QPointer<PreferencesGroup> safeAppsGroup(appsGroup);

  std::weak_ptr<std::function<void()>> weakRebuildApps = rebuildApps;
  *rebuildApps = [safeAppsGroup, safeBe, safeScope, resolveAppName, weakRebuildApps, toast = ctx.showToast]() {
    if (!safeAppsGroup || !safeBe) return;
    safeAppsGroup->clearRows();
    const QStringList apps = safeBe->pinnedDockApps();
    if (apps.isEmpty()) {
      addEmptyStatusRow(safeAppsGroup, IconId::Dock, QStringLiteral("No Pinned Applications"),
                        QStringLiteral("Pin applications to keep them permanently available in the Dock."));
      relayoutAncestors(safeAppsGroup);
      return;
    }
    const int count = static_cast<int>(apps.size());
    for (int i = 0; i < count; ++i) {
      const QString appId = apps[i];
      const QString displayName = resolveAppName(appId);
      const QString sub = (displayName.compare(appId, Qt::CaseInsensitive) == 0) ? QString() : appId;

      auto* suffix = makeReorderSuffix(
          i, count,
          [safeBe, safeScope, i, weakRebuildApps, toast](int delta) {
            auto* b = safeBe.data();
            if (!b) return;
            QStringList cur = b->pinnedDockApps();
            const int target = i + delta;
            if (i < 0 || i >= cur.size() || target < 0 || target >= cur.size()) return;
            cur.swapItemsAt(i, target);
            if (!b->setPinnedDockApps(cur)) {
              if (toast) toast(QStringLiteral("Failed to reorder pinned Dock apps"));
              return;
            }
            if (safeScope) {
              QTimer::singleShot(0, safeScope, [weakRebuildApps]() {
                if (auto fn = weakRebuildApps.lock(); fn && *fn) (*fn)();
              });
            }
          },
          [safeBe, safeScope, i, displayName, weakRebuildApps, toast]() {
            auto* b = safeBe.data();
            if (!b) return;
            QStringList cur = b->pinnedDockApps();
            if (i < 0 || i >= cur.size()) return;
            cur.removeAt(i);
            if (!b->setPinnedDockApps(cur)) {
              if (toast) toast(QStringLiteral("Failed to unpin %1 from the Dock").arg(displayName));
              return;
            }
            if (safeScope) {
              QTimer::singleShot(0, safeScope, [weakRebuildApps]() {
                if (auto fn = weakRebuildApps.lock(); fn && *fn) (*fn)();
              });
            }
          },
          /*canRemove=*/true);
      addActionRow(safeAppsGroup, displayName, sub, suffix, IconId::Dock);
    }
    relayoutAncestors(safeAppsGroup);
  };
  (*rebuildApps)();

  auto* addFolderBtn = makeActionButton(
      QStringLiteral("+ Add Folder…"), ButtonVariant::Utility,
      [safeWin, safeBe, toast = ctx.showToast]() {
        if (!safeWin || !safeBe) return;
        FileChooserSpec spec;
        spec.mode = FileChooserMode::OpenFolder;
        spec.title = QStringLiteral("Pin Folder to Dock");
        spec.acceptLabel = QStringLiteral("Pin Folder");
        spec.currentFolder = QDir::homePath();
        spec.onAccept = [safeBe, toast](const QStringList& paths) {
          auto* rawBe = safeBe.data();
          if (!rawBe || paths.isEmpty()) return;
          const QString folder = QDir::cleanPath(paths.first().trimmed());
          if (folder.isEmpty()) return;
          auto& pf = rawBe->settings().dock().pinnedFolders;
          QStringList cur = pf.get();
          if (cur.contains(folder)) {
            if (toast) toast(QStringLiteral("Folder is already pinned"));
            return;
          }
          cur.append(folder);
          pf.set(cur);
        };
        showFileChooser(safeWin, spec);
      },
      Tokens::ControlSize::Sm);
  auto* foldersGroup = makeGroup(root, QStringLiteral("Pinned Folders"), addFolderBtn);
  QPointer<PreferencesGroup> safeFoldersGroup(foldersGroup);

  auto rebuildFolders = std::make_shared<std::function<void()>>();
  *rebuildFolders = [safeFoldersGroup, safeBe]() {
    auto* grp = safeFoldersGroup.data();
    auto* rawBe = safeBe.data();
    if (!grp || !rawBe) return;
    grp->clearRows();
    const QStringList folders = rawBe->settings().dock().pinnedFolders.get();
    if (folders.isEmpty()) {
      addEmptyStatusRow(grp, IconId::Folder, QStringLiteral("No Pinned Folders"),
                        QStringLiteral("Add folders to pin them on the Dock for quick access."));
      relayoutAncestors(grp);
      return;
    }
    for (const QString& f : folders) {
      const QString base = QFileInfo(f).fileName();
      addActionRow(
          grp, base.isEmpty() ? f : base, f,
          makeActionButton(QStringLiteral("Remove"), ButtonVariant::Utility,
                           [safeBe, f]() {
                             auto* b = safeBe.data();
                             if (!b) return;
                             auto& pf = b->settings().dock().pinnedFolders;
                             QStringList cur = pf.get();
                             cur.removeAll(f);
                             pf.set(cur);
                           },
                           Tokens::ControlSize::Sm),
          IconId::Folder);
    }
    relayoutAncestors(grp);
  };
  pinnedFolders.observe(ctx.pageScope, [safeScope, rebuildFolders](const QStringList&) {
    if (safeScope) QTimer::singleShot(0, safeScope, [rebuildFolders]() { (*rebuildFolders)(); });
  }, false);
  (*rebuildFolders)();

  auto* resetGroup = makeGroup(root);
  addButtonRow(resetGroup, QStringLiteral("Reset Dock Items"), RowTone::Destructive,
               [safeWin, safeBe, rebuild = ctx.rebuildPage]() {
                 if (!safeWin || !safeBe) return;
                 showAlertDialog(safeWin, {
                     .icon = IconId::Reset,
                     .heading = QStringLiteral("Reset Dock Settings?"),
                     .body = QStringLiteral("Restore the default Dock layout, pinned folders, and visual preferences."),
                     .responses = {
                         {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
                         {QStringLiteral("reset"), QStringLiteral("Reset Dock"), RowTone::Destructive, true},
                     },
                     .onResponse = [safeBe, rebuild](const QString& id) {
                       if (id == QLatin1String("reset") && safeBe) {
                         safeBe->reset(QStringLiteral("dock"));
                         if (rebuild) rebuild();
                       }
                     },
                 });
               },
               IconId::Reset);
}

// Menu Bar & Control Centre Pages
void buildMenuBarPage(FlexItem* root, PageContext& ctx) {
  auto& s = ctx.backend->settings();
  auto& bar = s.bar();
  auto& sys = s.system();
  auto* g1 = makeGroup(root, QStringLiteral("Top Menu Bar"));
  auto* showBarRow = lerp::kit::ui::SwitchRow(QStringLiteral("Show Menu Bar"))
                         .icon(IconId::Menubar, ColorRole::TextMuted)
                         .get();
  auto* barHeightRow = lerp::kit::ui::SliderRow(QStringLiteral("Bar height"))
                           .range(24, 40)
                           .step(2)
                           .decimals(0)
                           .unitSuffix(QStringLiteral(" px"))
                           .sliderWidth(kNativeSliderWidth)
                           .value(28.0)
                           .get();
  g1->addRow(showBarRow);
  g1->addRow(barHeightRow);
  {
    auto barPanelId = std::make_shared<QString>(QStringLiteral("top-bar"));
    auto syncing = std::make_shared<bool>(false);
    QPointer<QObject> scopePtr(ctx.pageScope);
    QPointer<SwitchRow> showRowPtr(showBarRow);
    QPointer<SliderRow> heightRowPtr(barHeightRow);
    SettingsBackend* backend = ctx.backend;

    showBarRow->setOnToggled([scopePtr, backend, barPanelId, syncing](bool on) {
      if (!scopePtr || *syncing || barPanelId->isEmpty()) return;
      SettingsBackend::shellIpcAsync(
          scopePtr.data(),
          {QStringLiteral("panel"), QStringLiteral("set"), *barPanelId, QStringLiteral("enabled"),
           on ? QStringLiteral("true") : QStringLiteral("false")},
          [backend](ShellIpcStatus st, const QString&) {
            if (st != ShellIpcStatus::Ok) emit backend->toastMessage(QStringLiteral("Could not update menu bar"));
          });
    });
    barHeightRow->setOnValueChanged([scopePtr, backend, barPanelId, syncing](qreal v) {
      if (!scopePtr || *syncing || barPanelId->isEmpty()) return;
      SettingsBackend::shellIpcAsync(
          scopePtr.data(),
          {QStringLiteral("panel"), QStringLiteral("set"), *barPanelId, QStringLiteral("thicknessPx"),
           QString::number(static_cast<int>(std::lround(v)))},
          [backend](ShellIpcStatus st, const QString&) {
            if (st != ShellIpcStatus::Ok) emit backend->toastMessage(QStringLiteral("Could not update bar height"));
          });
    });

    SettingsBackend::shellIpcAsync(
        scopePtr.data(), {QStringLiteral("panel"), QStringLiteral("list")},
        [scopePtr, showRowPtr, heightRowPtr, barPanelId, syncing](ShellIpcStatus st, const QString& data) {
          if (!scopePtr || !showRowPtr || !heightRowPtr || st != ShellIpcStatus::Ok) return;
          const QJsonArray arr = QJsonDocument::fromJson(data.toUtf8()).array();
          for (const QJsonValue& v : arr) {
            const QJsonObject obj = v.toObject();
            if (obj.value(QStringLiteral("usesDock")).toBool()) continue;
            *barPanelId = obj.value(QStringLiteral("id")).toString();
            *syncing = true;
            showRowPtr->setChecked(obj.value(QStringLiteral("enabled")).toBool(true));
            heightRowPtr->setValue(static_cast<qreal>(obj.value(QStringLiteral("thicknessPx")).toInt(28)));
            *syncing = false;
            return;
          }
          barPanelId->clear();
          showRowPtr->setVisibleInLayout(false);
          heightRowPtr->setVisibleInLayout(false);
        });
  }
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("24-hour clock"))
          .bindChecked(SettingsCore::bind(bar.use24h, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show date"))
          .bindChecked(SettingsCore::bind(bar.showDate, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show weekday"))
          .bindChecked(SettingsCore::bind(bar.showWeekDay, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show week numbers"))
          .bindChecked(SettingsCore::bind(bar.showWeekNumbers, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show seconds"))
          .bindChecked(SettingsCore::bind(bar.showSeconds, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show system tray"))
          .bindChecked(SettingsCore::bind(bar.showTray, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Accessibility menu"))
          .subtitle(QStringLiteral("Display quick accessibility toggles in the top menu bar"))
          .icon(IconId::Accessibility, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(bar.showA11yMenu, ctx.pageScope))
          .get());
  addNavRow(g1, QStringLiteral("Control Centre"),
            QStringLiteral("Customize quick-toggle tiles and sliders"), {},
            IconId::Sliders, [nav = ctx.navigate]() { nav(QStringLiteral("control-center"), {}); });

  auto* g2 = makeGroup(root, QStringLiteral("Screenshots & Recording"));
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Save screenshots to disk"))
          .bindChecked(SettingsCore::bind(sys.screenshotSave, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Copy screenshots to clipboard"))
          .bindChecked(SettingsCore::bind(sys.screenshotClipboard, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Include system audio in recordings"))
          .bindChecked(SettingsCore::bind(sys.recordAudio, ctx.pageScope))
          .get());
}

void buildControlCenterPage(FlexItem* root, PageContext& ctx) {
  auto& ccControls = ctx.backend->settings().bar().ccControls;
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

  const QStringList enabled = ccControls.get();
  for (const auto& mod : kMods) {
    const QString id = QString::fromLatin1(mod.id);
    addSwitchRow(group, QString::fromLatin1(mod.label), {}, enabled.contains(id),
                 [&ccControls, id](bool on) {
                   QStringList cur = ccControls.get();
                   if (on && !cur.contains(id)) cur.append(id);
                   else if (!on) cur.removeAll(id);
                   ccControls.set(cur);
                 },
                 mod.icon);
  }
}

// Spotlight Page
void buildSpotlightPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& s = be->settings();
  auto& sp = s.spotlight();
  QPointer<SettingsBackend> safeBe(be);
  QPointer<QObject> safeScope(ctx.pageScope);

  auto* g1 = makeGroup(root, QStringLiteral("Spotlight Search"));
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Enable Spotlight"))
          .subtitle(QStringLiteral("Global command launcher and instant search overlay"))
          .icon(IconId::Search, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sp.spotlightEnabled, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show in Menu Bar"))
          .bindChecked(SettingsCore::bind(s.bar().showSearch, ctx.pageScope))
          .get());
  addNavRow(g1, QStringLiteral("Search Locations"),
            QStringLiteral("Folders searched by Spotlight"), {},
            IconId::Folder, [nav = ctx.navigate]() {
              if (nav) nav(QStringLiteral("spotlight-locations"), {});
            });

  struct ProviderSpec {
    QString id;
    QString title;
    QString subtitle;
    SettingsCore::Setting<bool>* setting;
  };
  const std::vector<ProviderSpec> kProviders = {
      {QStringLiteral("apps"), QStringLiteral("Applications"),
       QStringLiteral("Installed desktop apps and pinned commands"), &sp.spotlightApps},
      {QStringLiteral("files"), QStringLiteral("Files & Folders"),
       QStringLiteral("Documents, media, and indexed folders"), &sp.spotlightFiles},
      {QStringLiteral("windows"), QStringLiteral("Open Windows"), {}, &sp.spotlightWindows},
      {QStringLiteral("calc"), QStringLiteral("Calculator & Conversions"), {}, &sp.spotlightCalc},
      {QStringLiteral("actions"), QStringLiteral("System Actions"),
       QStringLiteral("Lock, sleep, theme toggles, and shell commands"), &sp.spotlightActions},
      {QStringLiteral("web"), QStringLiteral("Web Search"), {}, &sp.spotlightWeb},
  };

  auto canonicalOrder = [kProviders](const QStringList& raw) {
    QStringList out;
    for (const QString& item : raw) {
      const QString key = item.trimmed().toLower();
      const bool known = std::any_of(kProviders.begin(), kProviders.end(),
                                     [&key](const ProviderSpec& p) { return p.id == key; });
      if (known && !out.contains(key)) out.append(key);
    }
    for (const auto& p : kProviders) {
      if (!out.contains(p.id)) out.append(p.id);
    }
    return out;
  };

  auto* g2 = makeGroup(root, QStringLiteral("Search Sources"), nullptr,
                       QStringLiteral("Toggle and prioritize how Spotlight ranks result categories"));
  QPointer<PreferencesGroup> safeSourcesGroup(g2);

  auto rebuildSources = std::make_shared<std::function<void()>>();
  *rebuildSources = [safeSourcesGroup, safeBe, kProviders, canonicalOrder]() {
    auto* grp = safeSourcesGroup.data();
    auto* rawBe = safeBe.data();
    if (!grp || !rawBe) return;
    grp->clearRows();
    const QStringList order = canonicalOrder(rawBe->settings().spotlight().providerOrder.get());
    const int count = static_cast<int>(order.size());

    for (int i = 0; i < count; ++i) {
      const QString id = order[i];
      const auto it = std::find_if(kProviders.begin(), kProviders.end(),
                                   [&id](const ProviderSpec& p) { return p.id == id; });
      if (it == kProviders.end()) continue;

      auto* row = lerp::kit::ui::ActionRow(it->title)
                      .also([&it](ActionRow* r) {
                        if (!it->subtitle.isEmpty()) r->setSubtitle(it->subtitle);
                      })
                      .get();

      auto* suffix = makeReorderSuffix(
          i, count,
          [safeBe, i, canonicalOrder](int delta) {
            auto* b = safeBe.data();
            if (!b) return;
            auto& po = b->settings().spotlight().providerOrder;
            QStringList cur = canonicalOrder(po.get());
            const int target = i + delta;
            if (i < 0 || i >= cur.size() || target < 0 || target >= cur.size()) return;
            cur.swapItemsAt(i, target);
            po.set(cur);
          },
          {}, /*canRemove=*/false);
      auto* toggle = lerp::kit::ui::Switch()
                         .bindChecked(SettingsCore::bind(*it->setting, row))
                         .get();
      suffix->addChild(toggle, 0.0);
      row->addSuffix(suffix);
      grp->addRow(row);
    }
    relayoutAncestors(grp);
  };

  sp.providerOrder.observe(ctx.pageScope, [safeScope, rebuildSources](const QStringList&) {
    if (safeScope) QTimer::singleShot(0, safeScope, [rebuildSources]() { (*rebuildSources)(); });
  }, false);
  (*rebuildSources)();

  auto* g3 = makeGroup(root, QStringLiteral("Clipboard & Emoji"));
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Clipboard history"))
          .subtitle(QStringLiteral("Store recent copied text and snippets for quick recall"))
          .bindChecked(SettingsCore::bind(sp.clipHistory, ctx.pageScope))
          .get());
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Auto-paste on selection"))
          .bindChecked(SettingsCore::bind(sp.clipAutoPaste, ctx.pageScope))
          .get());
  addActionRow(g3, QStringLiteral("Clear recent emoji history"), {},
               makeActionButton(QStringLiteral("Clear"), ButtonVariant::Utility, [safeBe, toast = ctx.showToast]() {
                 auto* rawBe = safeBe.data();
                 if (!rawBe) return;
                 rawBe->settings().spotlight().emojiRecent.set({});
                 if (toast) toast(QStringLiteral("Recent emoji history cleared"));
               }, Tokens::ControlSize::Sm));
}

void buildSpotlightLocationsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& locations = be->settings().spotlight().searchLocations;
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  QPointer<QObject> safeScope(ctx.pageScope);

  auto* addFolderBtn = makeActionButton(
      QStringLiteral("+ Add Folder…"), ButtonVariant::Utility,
      [safeWin, safeBe, toast = ctx.showToast]() {
        if (!safeWin || !safeBe) return;
        FileChooserSpec spec;
        spec.mode = FileChooserMode::OpenFolder;
        spec.title = QStringLiteral("Add Spotlight Search Location");
        spec.acceptLabel = QStringLiteral("Add Folder");
        spec.currentFolder = QDir::homePath();
        spec.onAccept = [safeBe, toast](const QStringList& paths) {
          auto* rawBe = safeBe.data();
          if (!rawBe || paths.isEmpty()) return;
          const QString dir = QDir::cleanPath(paths.first().trimmed());
          if (dir.isEmpty()) return;
          auto& locs = rawBe->settings().spotlight().searchLocations;
          QStringList cur = locs.get();
          if (cur.contains(dir)) {
            if (toast) toast(QStringLiteral("Folder is already in Search Locations"));
            return;
          }
          cur.append(dir);
          locs.set(cur);
        };
        showFileChooser(safeWin, spec);
      },
      Tokens::ControlSize::Sm);

  auto* locGroup = makeGroup(root, {}, addFolderBtn,
                             QStringLiteral("Choose folders indexed by Spotlight file search"));
  QPointer<PreferencesGroup> safeLocGroup(locGroup);

  auto rebuildLocations = std::make_shared<std::function<void()>>();
  *rebuildLocations = [safeLocGroup, safeBe]() {
    auto* grp = safeLocGroup.data();
    auto* rawBe = safeBe.data();
    if (!grp || !rawBe) return;
    grp->clearRows();
    const QStringList dirs = rawBe->settings().spotlight().searchLocations.get();
    if (dirs.isEmpty()) {
      addEmptyStatusRow(
          grp, IconId::Folder, QStringLiteral("Default Home Indexing Active"),
          QStringLiteral("When no custom folders are listed, Spotlight automatically indexes your Home folder. Add folders above to customize search scope."));
      relayoutAncestors(grp);
      return;
    }
    for (const QString& dir : dirs) {
      const QString base = QFileInfo(dir).fileName();
      addActionRow(
          grp, base.isEmpty() ? dir : base, dir,
          makeActionButton(QStringLiteral("Remove"), ButtonVariant::Utility,
                           [safeBe, dir]() {
                             auto* b = safeBe.data();
                             if (!b) return;
                             auto& locs = b->settings().spotlight().searchLocations;
                             QStringList cur = locs.get();
                             cur.removeAll(dir);
                             locs.set(cur);
                           },
                           Tokens::ControlSize::Sm),
          IconId::Folder);
    }
    relayoutAncestors(grp);
  };

  locations.observe(ctx.pageScope, [safeScope, rebuildLocations](const QStringList&) {
    if (safeScope) QTimer::singleShot(0, safeScope, [rebuildLocations]() { (*rebuildLocations)(); });
  }, false);
  (*rebuildLocations)();
}

} // namespace lerp::settings
