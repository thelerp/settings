#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "AudioBridge.h"
#include "Brightness.h"

#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QQuickPaintedItem>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

QString shortDisplayTitle(const MonitorInfo& mon) {
  static const QRegularExpression kZeroTrail(QStringLiteral("\\s+0{4,}\\b"));
  static const QRegularExpression kCoLtd(QStringLiteral("\\bCo\\.?Ltd\\.?\\b"),
                                         QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kMultiSp(QStringLiteral("\\s+"));

  QString model = mon.model;
  model.remove(kZeroTrail);
  model = model.trimmed();
  if (!model.isEmpty() && model.size() <= 32) return model;

  QString desc = mon.description;
  desc.remove(kZeroTrail);
  desc.remove(kCoLtd);
  desc.replace(kMultiSp, QStringLiteral(" "));
  desc = desc.trimmed();
  const QStringList parts = desc.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if (parts.size() > 3) return parts.last();
  if (!desc.isEmpty()) return desc;
  return mon.name.isEmpty() ? QStringLiteral("Display") : mon.name;
}

// Dot-grid monitor topology stage using semantic ColorRole & Tokens.
class MonitorTopologyCanvas final : public QQuickPaintedItem {
public:
  explicit MonitorTopologyCanvas(QQuickItem* parent = nullptr)
      : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    setAcceptedMouseButtons(Qt::LeftButton);
    setImplicitHeight(134.0);
    setHeight(134.0);
    connect(&Theme::instance(), &Theme::changed, this, [this]() { update(); });
  }

  void setMonitors(std::vector<MonitorInfo> mons, int selectedIdx) {
    m_mons = std::move(mons);
    m_selected = selectedIdx;
    update();
  }

  void setSelected(int idx) {
    m_selected = idx;
    update();
  }

  void setOnSelect(std::function<void(int)> cb) { m_onSelect = std::move(cb); }

  void paint(QPainter* p) override {
    p->setRenderHint(QPainter::Antialiasing, true);
    const qreal w = width();
    const qreal h = height();
    if (w <= 2.0 || h <= 2.0) return;

    const qreal dpr = itemDpr(this);
    const QColor accent = resolveColor(ColorRole::Accent);
    const QColor dotCol = resolveColor(ColorRole::Border);
    const QColor bodyBg = resolveColor(ColorRole::SurfaceHigh);
    const QColor bodyBorder = resolveColor(ColorRole::BorderStrong);
    const QColor fgText = resolveColor(ColorRole::Text);
    const QColor fgMuted = resolveColor(ColorRole::TextMuted);
    const QColor standCol = resolveColor(ColorRole::SurfaceHighest);

    // Subtle dot grid
    p->setPen(Qt::NoPen);
    p->setBrush(dotCol);
    constexpr qreal step = 18.0;
    const qreal dotSz = std::max<qreal>(1.0 / dpr, snapPhys(1.5, dpr));
    for (qreal gx = 14.0; gx < w - 6.0; gx += step) {
      for (qreal gy = 14.0; gy < h - 4.0; gy += step) {
        p->drawRect(QRectF(snapPhys(gx, dpr), snapPhys(gy, dpr), dotSz, dotSz));
      }
    }

    std::vector<MonitorInfo> list = m_mons;
    if (list.empty()) {
      MonitorInfo d;
      d.name = QStringLiteral("DP-1");
      d.width = 2560;
      d.height = 1440;
      d.refreshRate = 60.0;
      list.push_back(d);
    }

    constexpr qreal kMonH = 76.0;
    const qreal kGap = Tokens::Space::Lg;
    qreal totalW = 0.0;
    std::vector<qreal> widths;
    widths.reserve(list.size());
    for (const auto& m : list) {
      const qreal aspect = std::clamp(static_cast<qreal>(m.width) / std::max<qreal>(1.0, m.height), 1.35, 2.05);
      const qreal mw = snapPhys(kMonH * aspect, dpr);
      widths.push_back(mw);
      totalW += mw;
    }
    if (list.size() > 1) totalW += kGap * static_cast<qreal>(list.size() - 1);

    qreal x = snapPhys((w - totalW) * 0.5, dpr);
    const qreal y = snapPhys(Tokens::Space::Xxl, dpr);
    m_hitRects.clear();
    m_hitRects.reserve(list.size());

    QFont nameFont(Theme::instance().fontFamily());
    nameFont.setPixelSize(Tokens::Type::BodySm);
    nameFont.setWeight(QFont::DemiBold);

    QFont resFont(Theme::instance().fontFamily());
    resFont.setPixelSize(Tokens::Type::Caption);
    resFont.setWeight(QFont::Normal);

    const qreal physPx = 1.0 / dpr;
    for (std::size_t i = 0; i < list.size(); ++i) {
      const auto& m = list[i];
      const qreal mw = widths[i];
      const bool sel = (static_cast<int>(i) == m_selected);
      const QRectF screen = snapPhysRect(QRectF(x, y, mw, kMonH), dpr);
      m_hitRects.push_back(screen);

      p->setBrush(bodyBg);
      if (sel) {
        const qreal halfPen = snapPhys(Tokens::Border::Ring * 0.5, dpr);
        p->setPen(QPen(accent, Tokens::Border::Ring));
        p->drawRoundedRect(screen.adjusted(halfPen, halfPen, -halfPen, -halfPen), Tokens::Radius::Md, Tokens::Radius::Md);
      } else {
        const qreal halfPen = physPx * 0.5;
        p->setPen(QPen(bodyBorder, Tokens::Border::Hairline));
        p->drawRoundedRect(screen.adjusted(halfPen, halfPen, -halfPen, -halfPen), Tokens::Radius::Md, Tokens::Radius::Md);
      }

      // Subtle top bar accent line inside monitor diagram
      p->setPen(Qt::NoPen);
      p->setBrush(bodyBorder);
      p->drawRoundedRect(snapPhysRect(QRectF(screen.left() + 6.0, screen.top() + 6.0, screen.width() - 12.0, 3.0), dpr), 1.5, 1.5);

      p->setFont(nameFont);
      p->setPen(fgText);
      p->drawText(QRectF(screen.left() + 4.0, screen.top() + 24.0, screen.width() - 8.0, 18.0),
                  Qt::AlignHCenter | Qt::AlignVCenter, m.name);

      p->setFont(resFont);
      p->setPen(fgMuted);
      p->drawText(QRectF(screen.left() + 4.0, screen.top() + 44.0, screen.width() - 8.0, 16.0),
                  Qt::AlignHCenter | Qt::AlignVCenter,
                  QStringLiteral("%1 × %2").arg(m.width).arg(m.height));

      // Minimal stand neck + foot
      const qreal cx = snapPhys(screen.center().x(), dpr);
      p->setPen(Qt::NoPen);
      p->setBrush(standCol);
      p->drawRect(snapPhysRect(QRectF(cx - 7.0, screen.bottom(), 14.0, 9.0), dpr));
      p->setBrush(bodyBorder);
      p->drawRoundedRect(snapPhysRect(QRectF(cx - 22.0, screen.bottom() + 9.0, 44.0, 3.0), dpr), 1.5, 1.5);

      x = snapPhys(x + mw + kGap, dpr);
    }
  }

protected:
  void itemChange(ItemChange change, const ItemChangeData& value) override {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) update();
  }

  void mousePressEvent(QMouseEvent* ev) override {
    const QPointF pt = ev->position();
    for (std::size_t i = 0; i < m_hitRects.size(); ++i) {
      if (m_hitRects[i].contains(pt)) {
        m_selected = static_cast<int>(i);
        update();
        if (m_onSelect) m_onSelect(m_selected);
        ev->accept();
        return;
      }
    }
    ev->ignore();
  }

private:
  std::vector<MonitorInfo> m_mons;
  std::vector<QRectF> m_hitRects;
  int m_selected = 0;
  std::function<void(int)> m_onSelect;
};

} // namespace

// Displays Page
void buildDisplaysPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* bright = be->brightness();
  auto selectedIdx = std::make_shared<int>(0);

  // Display topology card (native Card with Radius::Card = 14dp)
  auto* topoBody = new FlexItem(FlexDirection::Column);
  topoBody->setSpacing(Tokens::Space::Sm);
  auto* stage = new MonitorTopologyCanvas();
  topoBody->addChild(stage, 0.0);

  topoBody->addChild(new Divider(false), 0.0);

  auto* footer = new FlexItem(FlexDirection::Row);
  footer->setPadding(Tokens::Space::Xs, Tokens::Space::None);
  footer->setAlign(FlexAlign::Center);

  auto* footTitle = new Label();
  footTitle->setText(QStringLiteral("Primary Display"));
  footTitle->setFontSize(Tokens::Type::BodySm);
  footTitle->setFontWeight(QFont::Medium);
  footTitle->setColorRole(ColorRole::Text);
  footer->addChild(footTitle, 1.0);

  auto* footSpec = new Label();
  footSpec->setText(QStringLiteral(""));
  footSpec->setFontSize(Tokens::Type::Label);
  footSpec->setColorRole(ColorRole::TextMuted);
  footSpec->setTextAlign(TextAlign::End);
  footer->addChild(footSpec, 0.0);
  topoBody->addChild(footer, 0.0);
  makeContentCard(root, topoBody);

  // Configuration Group
  auto* cfgGroup = makeGroup(root, QStringLiteral("Configuration"));

  auto resTargets = std::make_shared<std::vector<std::pair<int, int>>>();
  auto* resCombo = addComboRow(
      cfgGroup, QStringLiteral("Resolution"), {},
      {QStringLiteral("3840 × 2160 (Native)")}, 0,
      [be, selectedIdx, resTargets](int idx) {
        const auto& mons = be->monitors();
        if (mons.empty() || idx < 0 || idx >= static_cast<int>(resTargets->size())) return;
        const auto& m = mons[static_cast<std::size_t>(std::min(*selectedIdx, static_cast<int>(mons.size()) - 1))];
        const auto [rw, rh] = (*resTargets)[static_cast<std::size_t>(idx)];
        be->hyprCommand(QStringLiteral("keyword monitor %1,%2x%3@%4,%5x%6,%7")
                            .arg(m.name)
                            .arg(rw)
                            .arg(rh)
                            .arg(m.refreshRate, 0, 'f', 2)
                            .arg(m.x)
                            .arg(m.y)
                            .arg(m.scale, 0, 'f', 2));
        be->refreshMonitors();
      },
      IconId::Monitor);

  auto hzTargets = std::make_shared<std::vector<double>>();
  auto* hzCombo = addComboRow(
      cfgGroup, QStringLiteral("Refresh rate"), {},
      {QStringLiteral("60 Hz")}, 0,
      [be, selectedIdx, hzTargets](int idx) {
        const auto& mons = be->monitors();
        if (mons.empty() || idx < 0 || idx >= static_cast<int>(hzTargets->size())) return;
        const auto& m = mons[static_cast<std::size_t>(std::min(*selectedIdx, static_cast<int>(mons.size()) - 1))];
        be->hyprCommand(QStringLiteral("keyword monitor %1,%2x%3@%4,%5x%6,%7")
                            .arg(m.name)
                            .arg(m.width)
                            .arg(m.height)
                            .arg((*hzTargets)[static_cast<std::size_t>(idx)], 0, 'f', 2)
                            .arg(m.x)
                            .arg(m.y)
                            .arg(m.scale, 0, 'f', 2));
        be->refreshMonitors();
      });

  const std::vector<double> scaleVals = {1.0, 1.25, 1.5, 1.75, 2.0};
  const std::vector<QString> scaleLabels = {
      QStringLiteral("100%"), QStringLiteral("125%"), QStringLiteral("150%"),
      QStringLiteral("175%"), QStringLiteral("200%"),
  };
  auto* scaleCombo = addComboRow(
      cfgGroup, QStringLiteral("Display scale"), {},
      scaleLabels, 0,
      [be, selectedIdx, scaleVals](int idx) {
        const auto& mons = be->monitors();
        if (mons.empty() || idx < 0 || idx >= static_cast<int>(scaleVals.size())) return;
        const auto& m = mons[static_cast<std::size_t>(std::min(*selectedIdx, static_cast<int>(mons.size()) - 1))];
        be->hyprCommand(QStringLiteral("keyword monitor %1,%2x%3@%4,%5x%6,%7")
                            .arg(m.name)
                            .arg(m.width)
                            .arg(m.height)
                            .arg(m.refreshRate, 0, 'f', 2)
                            .arg(m.x)
                            .arg(m.y)
                            .arg(scaleVals[static_cast<std::size_t>(idx)], 0, 'f', 2));
        be->refreshMonitors();
      });

  // Brightness: native sysfs backlight OR external DDC/CI monitor
  if (bright->available()) {
    addNativeSliderRow(cfgGroup, QStringLiteral("Brightness"), QStringLiteral("Backlight level"),
                       5, 100, 1, std::clamp(bright->percent(), 5, 100),
                       QStringLiteral("%"), 0,
                       [bright](double v) { bright->setBrightness(static_cast<int>(std::lround(v))); },
                       IconId::Sun);
  } else if (be->ddcAvailable()) {
    auto* ddcRow = addNativeSliderRow(
        cfgGroup, QStringLiteral("Brightness"), QStringLiteral("External DDC/CI monitor"),
        5, 100, 1, std::clamp(be->ddcPercent(), 5, 100),
        QStringLiteral("%"), 0,
        [be](double v) { be->setDdcBrightness(static_cast<int>(std::lround(v))); },
        IconId::Sun);
    QObject::connect(be, &SettingsBackend::ddcBrightnessReady, ctx.pageScope,
                     [ddcRow](int pct) { ddcRow->setValue(pct); });
    be->refreshDdcBrightness();
  }

  addNavRow(cfgGroup, QStringLiteral("Rotation & arrangement"),
            QStringLiteral("Configure orientation, monitor position, and output specs"), {},
            IconId::Sliders,
            [be, selectedIdx, nav = ctx.navigate]() {
              QVariantMap p;
              p.insert(QStringLiteral("index"), *selectedIdx);
              if (!be->monitors().empty()) {
                p.insert(QStringLiteral("name"),
                         be->monitors()[static_cast<std::size_t>(std::min(*selectedIdx, static_cast<int>(be->monitors().size()) - 1))].name);
              }
              nav(QStringLiteral("display-monitor"), p);
            });

  // Night Light Group
  auto* nightGroup = makeGroup(root, QStringLiteral("Night Light"));
  const bool nightOn = be->getBool(QStringLiteral("system"), QStringLiteral("nightOn"), false);

  auto tempHandle = std::make_shared<SliderHandle>();
  addSwitchRow(nightGroup, QStringLiteral("Night light"),
               QStringLiteral("Shift display colors warmer in the evening"),
               nightOn,
               [be, tempHandle](bool on) {
                 be->set(QStringLiteral("system"), QStringLiteral("nightOn"), on);
                 tempHandle->setEnabled(on);
               },
               IconId::Moon);
  const int curTemp = std::clamp(be->getInt(QStringLiteral("system"), QStringLiteral("nightTemp"), 4000), 2500, 6000);
  *tempHandle = addFormattedSliderRow(
      nightGroup, QStringLiteral("Color temperature"), {},
      2500, 6000, 100, curTemp,
      [](double v) { return QStringLiteral("%1 K").arg(static_cast<int>(std::lround(v / 100.0)) * 100); },
      [be](double v) {
        be->set(QStringLiteral("system"), QStringLiteral("nightTemp"), static_cast<int>(std::lround(v / 100.0)) * 100);
      },
      QStringLiteral("Warm"), QStringLiteral("Neutral"), nightOn);

  auto syncSelectedMonitor = [be, selectedIdx, footTitle, footSpec, resCombo, resTargets, hzCombo, hzTargets, scaleCombo, scaleVals]() {
    const auto& mons = be->monitors();
    if (mons.empty()) return;
    *selectedIdx = std::clamp(*selectedIdx, 0, static_cast<int>(mons.size()) - 1);
    const auto& sm = mons[static_cast<std::size_t>(*selectedIdx)];

    footTitle->setText(shortDisplayTitle(sm));
    footSpec->setText(QStringLiteral("%1 · %2 × %3 · %4 Hz")
                          .arg(sm.name)
                          .arg(sm.width)
                          .arg(sm.height)
                          .arg(static_cast<int>(std::lround(sm.refreshRate))));

    resTargets->clear();
    std::vector<QString> resOpts;
    resOpts.push_back(QStringLiteral("%1 × %2 (Native)").arg(sm.width).arg(sm.height));
    resTargets->push_back({sm.width, sm.height});
    if (sm.width != 2560 || sm.height != 1440) {
      resOpts.push_back(QStringLiteral("2560 × 1440"));
      resTargets->push_back({2560, 1440});
    }
    if (sm.width != 1920 || sm.height != 1080) {
      resOpts.push_back(QStringLiteral("1920 × 1080"));
      resTargets->push_back({1920, 1080});
    }
    resCombo->setOptions(resOpts);
    resCombo->setSelectedIndex(0);

    hzTargets->clear();
    std::vector<QString> hzOpts;
    const QString curPrefix = QStringLiteral("%1x%2@").arg(sm.width).arg(sm.height);
    for (const QString& mode : sm.availableModes) {
      if (!mode.startsWith(curPrefix)) continue;
      QString hzStr = mode.mid(curPrefix.size());
      hzStr.remove(QStringLiteral("Hz"), Qt::CaseInsensitive);
      bool ok = false;
      const double hz = hzStr.toDouble(&ok);
      if (!ok || hz < 20.0) continue;
      const int rounded = static_cast<int>(std::lround(hz));
      const QString lbl = QStringLiteral("%1 Hz").arg(rounded);
      if (std::find(hzOpts.begin(), hzOpts.end(), lbl) == hzOpts.end()) {
        hzOpts.push_back(lbl);
        hzTargets->push_back(hz);
      }
    }
    if (hzOpts.empty()) {
      hzOpts.push_back(QStringLiteral("%1 Hz").arg(static_cast<int>(std::lround(sm.refreshRate))));
      hzTargets->push_back(sm.refreshRate);
    }
    int bestHz = 0;
    double bestHzDiff = 999.0;
    for (int k = 0; k < static_cast<int>(hzTargets->size()); ++k) {
      const double d = std::abs((*hzTargets)[static_cast<std::size_t>(k)] - sm.refreshRate);
      if (d < bestHzDiff) { bestHzDiff = d; bestHz = k; }
    }
    hzCombo->setOptions(hzOpts);
    hzCombo->setSelectedIndex(bestHz);

    int best = 0;
    double bestDiff = 99.0;
    for (int k = 0; k < static_cast<int>(scaleVals.size()); ++k) {
      const double d = std::abs(scaleVals[static_cast<std::size_t>(k)] - sm.scale);
      if (d < bestDiff) { bestDiff = d; best = k; }
    }
    scaleCombo->setSelectedIndex(best);
  };

  stage->setOnSelect([selectedIdx, syncSelectedMonitor](int i) {
    *selectedIdx = i;
    syncSelectedMonitor();
  });

  auto rebuildMonitors = [be, stage, selectedIdx, syncSelectedMonitor]() {
    const auto& mons = be->monitors();
    if (!mons.empty()) *selectedIdx = std::clamp(*selectedIdx, 0, static_cast<int>(mons.size()) - 1);
    stage->setMonitors(mons, *selectedIdx);
    syncSelectedMonitor();
  };

  QObject::connect(be, &SettingsBackend::monitorsReady, ctx.pageScope, rebuildMonitors);
  if (!be->monitors().empty()) rebuildMonitors();
  be->refreshMonitors();
}

void buildDisplayDetailPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  const auto& mons = be->monitors();
  const int idx = std::clamp(ctx.props.value(QStringLiteral("index"), 0).toInt(), 0,
                             std::max(0, static_cast<int>(mons.size()) - 1));
  if (mons.empty()) {
    makeStatusCard(root, IconId::Monitor, QStringLiteral("No active output"),
                   QStringLiteral("Connect a display to inspect its orientation and mode specifications."));
    return;
  }
  const auto m = mons[static_cast<std::size_t>(idx)];

  auto* g1 = makeGroup(root, QStringLiteral("Orientation"));
  const std::vector<QString> rots = {
      QStringLiteral("Standard (0°)"), QStringLiteral("90° Counter-clockwise"),
      QStringLiteral("180° Flipped"), QStringLiteral("270° Clockwise"),
  };
  addComboRow(g1, QStringLiteral("Rotation"), QStringLiteral("Rotate the desktop orientation on this output"),
              rots, std::clamp(m.transform, 0, 3), [be, m](int t) {
                be->hyprCommand(QStringLiteral("keyword monitor %1,%2x%3@%4,%5x%6,%7,transform,%8")
                                    .arg(m.name)
                                    .arg(m.width)
                                    .arg(m.height)
                                    .arg(m.refreshRate, 0, 'f', 2)
                                    .arg(m.x)
                                    .arg(m.y)
                                    .arg(m.scale, 0, 'f', 2)
                                    .arg(t));
                be->refreshMonitors();
              },
              IconId::Monitor);

  auto* g2 = makeGroup(root, QStringLiteral("Output Specifications"));
  addValueRow(g2, QStringLiteral("Connector"), m.name);
  addValueRow(g2, QStringLiteral("Model"), shortDisplayTitle(m));
  addValueRow(g2, QStringLiteral("Native resolution"), QStringLiteral("%1 × %2").arg(m.width).arg(m.height));
  addValueRow(g2, QStringLiteral("Refresh rate"), QStringLiteral("%1 Hz").arg(static_cast<int>(std::lround(m.refreshRate))));
  addValueRow(g2, QStringLiteral("Scale factor"), QStringLiteral("%1%").arg(static_cast<int>(std::lround(m.scale * 100.0))));
  addValueRow(g2, QStringLiteral("Coordinates"), QStringLiteral("(%1, %2)").arg(m.x).arg(m.y));
}

// Sound Page
void buildSoundPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* audio = be->audio();

  auto* outGroup = makeGroup(root, QStringLiteral("Output"));
  auto sinkNames = std::make_shared<QStringList>();
  auto* outCombo = addComboRow(outGroup, QStringLiteral("Output device"), {},
                               {QStringLiteral("Default Output")}, 0,
                               [be, sinkNames](int idx) {
                                 if (idx >= 0 && idx < sinkNames->size()) {
                                   be->setDefaultAudioNodeAsync((*sinkNames)[idx], false);
                                 }
                               },
                               IconId::Speaker);

  // Native SliderRow for output volume with clickable mute prefix button
  auto mutedPtr = std::make_shared<bool>(false);
  auto* muteBtn = makeIconButton(IconId::Volume, {}, Tokens::ControlSize::Sm, 15.0, ButtonVariant::Ghost);
  muteBtn->setOnClick([be, muteBtn, mutedPtr]() {
    *mutedPtr = !*mutedPtr;
    be->setOutputMuted(*mutedPtr);
    muteBtn->setIcon(*mutedPtr ? IconId::VolumeMute : IconId::Volume);
  });

  auto* outVolRow = addNativeSliderRow(
      outGroup, QStringLiteral("Output volume"), {},
      0, 100, 1, 70, QStringLiteral("%"), 0,
      [be](double v) { be->setOutputVolumePercent(static_cast<int>(std::lround(v))); });
  outVolRow->addPrefix(muteBtn);

  auto balSlider = addFormattedSliderRow(
      outGroup, QStringLiteral("Balance"), {},
      -1.0, 1.0, 0.05, 0.0,
      [](double v) {
        if (std::abs(v) < 0.04) return QStringLiteral("Center");
        return v < 0 ? QStringLiteral("L %1%").arg(static_cast<int>(std::lround(-v * 100)))
                     : QStringLiteral("R %1%").arg(static_cast<int>(std::lround(v * 100)));
      },
      [be](double v) { be->setSinkBalanceAsync(v); }, QStringLiteral("Left"), QStringLiteral("Right"));

  auto* inGroup = makeGroup(root, QStringLiteral("Input"));
  auto srcNames = std::make_shared<QStringList>();
  auto* inCombo = addComboRow(inGroup, QStringLiteral("Input device"), {},
                              {QStringLiteral("Default Microphone")}, 0,
                              [be, srcNames](int idx) {
                                if (idx >= 0 && idx < srcNames->size()) {
                                  be->setDefaultAudioNodeAsync((*srcNames)[idx], true);
                                }
                              },
                              IconId::Mic);
  auto* inVol = addNativeSliderRow(
      inGroup, QStringLiteral("Input volume"), {},
      0, 100, 1, 75, QStringLiteral("%"), 0,
      [be](double v) { be->setInputVolumePercent(static_cast<int>(std::lround(v))); });

  auto* fxGroup = makeGroup(root, QStringLiteral("Sound Effects"));
  addSwitchRow(fxGroup, QStringLiteral("Play interface sound effects"),
               QStringLiteral("Subtle feedback for notifications, alerts, and system events"),
               be->getBool(QStringLiteral("system"), QStringLiteral("uiSounds"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("uiSounds"), on); },
               IconId::Volume);

  auto applyAudioSnap = [be, outCombo, inCombo, outVolRow, muteBtn, mutedPtr, inVol, sinkNames, srcNames]() {
    const auto& snap = be->audioSnapshot();
    std::vector<QString> sLabels;
    sinkNames->clear();
    int selSink = 0;
    for (int i = 0; i < static_cast<int>(snap.sinks.size()); ++i) {
      const auto& s = snap.sinks[static_cast<std::size_t>(i)];
      sLabels.push_back(s.description);
      sinkNames->push_back(s.name);
      if (s.isDefault) {
        selSink = i;
        outVolRow->setValue(std::clamp(s.volumePercent, 0, 100));
        *mutedPtr = s.muted;
        muteBtn->setIcon(s.muted ? IconId::VolumeMute : IconId::Volume);
      }
    }
    if (!sLabels.empty()) {
      outCombo->setOptions(sLabels);
      outCombo->setSelectedIndex(selSink);
    } else {
      outCombo->setOptions({QStringLiteral("Default Output")});
      outCombo->setSelectedIndex(0);
    }

    std::vector<QString> inLabels;
    srcNames->clear();
    int selSrc = 0;
    for (int i = 0; i < static_cast<int>(snap.sources.size()); ++i) {
      const auto& s = snap.sources[static_cast<std::size_t>(i)];
      inLabels.push_back(s.description);
      srcNames->push_back(s.name);
      if (s.isDefault) {
        selSrc = i;
        inVol->setValue(std::clamp(s.volumePercent, 0, 100));
      }
    }
    if (!inLabels.empty()) {
      inCombo->setOptions(inLabels);
      inCombo->setSelectedIndex(selSrc);
    } else {
      inCombo->setOptions({QStringLiteral("Default Microphone")});
      inCombo->setSelectedIndex(0);
    }
  };

  QObject::connect(be, &SettingsBackend::audioDevicesReady, ctx.pageScope, applyAudioSnap);
  QObject::connect(audio, &AudioBridge::soundInfoReady, ctx.pageScope,
                   [balSlider](const QVariantMap& info) {
                     if (info.contains(QStringLiteral("balance"))) {
                       balSlider.setValue(std::clamp(info.value(QStringLiteral("balance")).toDouble(), -1.0, 1.0));
                     }
                   });
  if (!be->audioSnapshot().sinks.empty() || !be->audioSnapshot().sources.empty()) applyAudioSnap();
  be->refreshAudioDevices();
  audio->refreshSoundInfo();
}

// Notifications Page
void buildNotificationsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Alerts & Banners"));
  addSwitchRow(g1, QStringLiteral("Enable notifications"),
               QStringLiteral("Show desktop banners and collect alerts in Notification Center"),
               be->getBool(QStringLiteral("notifications"), QStringLiteral("notificationsEnabled"), true),
               [be](bool on) { be->set(QStringLiteral("notifications"), QStringLiteral("notificationsEnabled"), on); },
               IconId::Bell);
  addSwitchRow(g1, QStringLiteral("Do Not Disturb"),
               QStringLiteral("Silence incoming banners and alerts while keeping history"),
               be->getBool(QStringLiteral("notifications"), QStringLiteral("notifDnd"), false),
               [be](bool on) { be->set(QStringLiteral("notifications"), QStringLiteral("notifDnd"), on); },
               IconId::BellOff);
  addSwitchRow(g1, QStringLiteral("Notification sounds"),
               QStringLiteral("Play sound effects when alerts arrive"),
               be->getBool(QStringLiteral("system"), QStringLiteral("uiSounds"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("uiSounds"), on); });
  addSwitchRow(g1, QStringLiteral("Screenshot preview banner"),
               QStringLiteral("Show a preview banner after taking a screenshot"),
               be->getBool(QStringLiteral("system"), QStringLiteral("screenshotNotify"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("screenshotNotify"), on); });

  auto* g2 = makeGroup(root, QStringLiteral("Preview"));
  addActionRow(g2, QStringLiteral("Send test notification"),
               QStringLiteral("Preview banner layout and sound delivery"),
               makeActionButton(QStringLiteral("Send Test"), ButtonVariant::Utility, [toast = ctx.showToast]() {
                 QProcess::startDetached(QStringLiteral("notify-send"),
                                         {QStringLiteral("-a"), QStringLiteral("Lerp Settings"),
                                          QStringLiteral("Notifications Active"),
                                          QStringLiteral("Desktop banners are working properly.")});
                 if (toast) toast(QStringLiteral("Test notification sent"));
               }, Tokens::ControlSize::Sm),
               IconId::Bell);
}

// Focus Page
void buildFocusPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Focus & Attention"));
  addSwitchRow(g1, QStringLiteral("Do Not Disturb"),
               QStringLiteral("Pause notification popups and sounds across the desktop"),
               be->getBool(QStringLiteral("notifications"), QStringLiteral("notifDnd"), false),
               [be](bool on) { be->set(QStringLiteral("notifications"), QStringLiteral("notifDnd"), on); },
               IconId::Moon);
  addSwitchRow(g1, QStringLiteral("Keep Awake (Caffeine)"),
               QStringLiteral("Prevent automatic screen dimming, locking, and system sleep"),
               be->getBool(QStringLiteral("power"), QStringLiteral("keepAwake"), false),
               [be](bool on) { be->set(QStringLiteral("power"), QStringLiteral("keepAwake"), on); },
               IconId::Zap);
}

} // namespace lerp::settings
