#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "AudioBridge.h"
#include "Brightness.h"
#include "SystemTypes.hpp"

#include <lerp/kit/UI.hpp>

#include <QFileInfo>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QQuickPaintedItem>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

constexpr qreal kAppSearchWidth = 220.0;
constexpr int kMaxVisibleAppRows = 60;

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

QSizeF monitorLogicalSize(const MonitorInfo& mon) noexcept {
  const double effScale = (std::isfinite(mon.scale) && mon.scale > 0.0) ? mon.scale : 1.0;
  const bool rotated = (mon.transform % 2) == 1;
  const double w = static_cast<double>(rotated ? mon.height : mon.width) / effScale;
  const double h = static_cast<double>(rotated ? mon.width : mon.height) / effScale;
  return QSizeF(std::max(320.0, w), std::max(200.0, h));
}

QString formatAlertSoundValue(const QString& value) {
  const QString trimmed = value.trimmed();
  if (trimmed.isEmpty()) return QStringLiteral("Default");
  if (trimmed.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0) {
    return QStringLiteral("None");
  }
  const QString formatted = AudioBridge::formatSoundLabel(QFileInfo(trimmed).fileName());
  return formatted.isEmpty() ? trimmed : formatted;
}

QString formatColorKind(const QString& kind) {
  const QString k = kind.trimmed().toLower();
  if (k == QLatin1String("display")) return QStringLiteral("Display");
  if (k == QLatin1String("printer")) return QStringLiteral("Printer");
  if (k == QLatin1String("webcam")) return QStringLiteral("Webcam");
  if (k == QLatin1String("camera")) return QStringLiteral("Camera");
  if (k == QLatin1String("scanner")) return QStringLiteral("Scanner");
  if (k.isEmpty()) return QStringLiteral("Color Device");
  return k.at(0).toUpper() + k.mid(1);
}

IconId iconForColorKind(const QString& kind) {
  const QString k = kind.trimmed().toLower();
  if (k == QLatin1String("display")) return IconId::Monitor;
  if (k == QLatin1String("printer")) return IconId::Printer;
  if (k == QLatin1String("webcam") || k == QLatin1String("camera")) return IconId::Camera;
  return IconId::Palette;
}

class MonitorTopologyCanvas final : public QQuickPaintedItem {
public:
  explicit MonitorTopologyCanvas(QQuickItem* parent = nullptr)
      : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    setAcceptedMouseButtons(Qt::LeftButton);
    setImplicitHeight(176.0);
    setHeight(176.0);
    connect(&Theme::instance(), &Theme::changed, this, [this]() { update(); });
  }

  void setMonitors(std::vector<MonitorInfo> mons, int selectedIdx) {
    m_mons = std::move(mons);
    m_selected = selectedIdx;
    m_dragIdx = -1;
    m_dragMoved = false;
    update();
  }

  void setSelected(int idx) {
    m_selected = idx;
    update();
  }

  void setOnSelect(std::function<void(int)> cb) { m_onSelect = std::move(cb); }

  void setOnArrangementChanged(std::function<void(const std::vector<MonitorInfo>&)> cb) {
    m_onArrangementChanged = std::move(cb);
  }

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

    p->setPen(Qt::NoPen);
    p->setBrush(dotCol);
    constexpr qreal kGridStep = 18.0;
    const qreal dotSz = std::max<qreal>(1.0 / dpr, snapPhys(1.5, dpr));
    for (qreal gx = Tokens::Space::Md; gx < w - Tokens::Space::Sm; gx += kGridStep) {
      for (qreal gy = Tokens::Space::Md; gy < h - Tokens::Space::Xs; gy += kGridStep) {
        p->drawRect(QRectF(snapPhys(gx, dpr), snapPhys(gy, dpr), dotSz, dotSz));
      }
    }

    std::vector<MonitorInfo> list = m_mons;
    if (list.empty()) {
      MonitorInfo fallback;
      fallback.name = QStringLiteral("DP-1");
      fallback.width = 2560;
      fallback.height = 1440;
      fallback.refreshRate = 60.0;
      list.push_back(fallback);
    }

    if (m_dragIdx < 0) {
      computeViewport(list, w, h);
    }

    m_hitRects.clear();
    m_hitRects.resize(list.size());

    QFont nameFont(Theme::instance().fontFamily());
    nameFont.setPixelSize(Tokens::Type::BodySm);
    nameFont.setWeight(QFont::DemiBold);

    QFont resFont(Theme::instance().fontFamily());
    resFont.setPixelSize(Tokens::Type::Caption);
    resFont.setWeight(QFont::Normal);

    const qreal physPx = 1.0 / dpr;
    std::vector<std::size_t> drawOrder(list.size());
    for (std::size_t i = 0; i < list.size(); ++i) drawOrder[i] = i;
    if (m_dragIdx >= 0 && static_cast<std::size_t>(m_dragIdx) < drawOrder.size()) {
      const std::size_t dragged = static_cast<std::size_t>(m_dragIdx);
      drawOrder.erase(std::remove(drawOrder.begin(), drawOrder.end(), dragged), drawOrder.end());
      drawOrder.push_back(dragged);
    }

    for (const std::size_t i : drawOrder) {
      const auto& m = list[i];
      const QSizeF lsz = monitorLogicalSize(m);
      const qreal sx = m_originX + static_cast<qreal>(m.x) * m_scale;
      const qreal sy = m_originY + static_cast<qreal>(m.y) * m_scale;
      const qreal sw = std::max<qreal>(72.0, lsz.width() * m_scale);
      const qreal sh = std::max<qreal>(48.0, lsz.height() * m_scale);
      const QRectF screen = snapPhysRect(QRectF(sx, sy, sw, sh), dpr);
      m_hitRects[i] = screen;

      const bool sel = (static_cast<int>(i) == m_selected);
      const bool dragging = (static_cast<int>(i) == m_dragIdx);

      p->save();
      if (m.disabled) p->setOpacity(Tokens::Opacity::Disabled);

      p->setBrush(bodyBg);
      if (sel || dragging) {
        const qreal halfPen = snapPhys(Tokens::Border::Ring * 0.5, dpr);
        p->setPen(QPen(accent, Tokens::Border::Ring));
        p->drawRoundedRect(screen.adjusted(halfPen, halfPen, -halfPen, -halfPen),
                           Tokens::Radius::Md, Tokens::Radius::Md);
      } else {
        const qreal halfPen = physPx * 0.5;
        p->setPen(QPen(bodyBorder, Tokens::Border::Hairline));
        p->drawRoundedRect(screen.adjusted(halfPen, halfPen, -halfPen, -halfPen),
                           Tokens::Radius::Md, Tokens::Radius::Md);
      }

      p->setPen(Qt::NoPen);
      p->setBrush(bodyBorder);
      p->drawRoundedRect(snapPhysRect(QRectF(screen.left() + Tokens::Space::Sm,
                                             screen.top() + Tokens::Space::Sm,
                                             std::max<qreal>(12.0, screen.width() - Tokens::Space::Lg),
                                             3.0),
                                      dpr),
                         Tokens::Radius::Xs * 0.5, Tokens::Radius::Xs * 0.5);

      const qreal midY = screen.center().y();
      p->setFont(nameFont);
      p->setPen(fgText);
      p->drawText(QRectF(screen.left() + Tokens::Space::Xs, midY - 14.0,
                         screen.width() - Tokens::Space::Sm, 18.0),
                  Qt::AlignHCenter | Qt::AlignVCenter, m.name);

      p->setFont(resFont);
      p->setPen(fgMuted);
      const QString subText = m.disabled
          ? QStringLiteral("Disabled")
          : (dragging ? QStringLiteral("%1, %2").arg(m.x).arg(m.y)
                      : QStringLiteral("%1 × %2").arg(m.width).arg(m.height));
      p->drawText(QRectF(screen.left() + Tokens::Space::Xs, midY + 4.0,
                         screen.width() - Tokens::Space::Sm, 16.0),
                  Qt::AlignHCenter | Qt::AlignVCenter, subText);

      if (screen.bottom() + Tokens::Space::Md < h) {
        const qreal cx = snapPhys(screen.center().x(), dpr);
        p->setPen(Qt::NoPen);
        p->setBrush(standCol);
        p->drawRect(snapPhysRect(QRectF(cx - 6.0, screen.bottom(), 12.0, 8.0), dpr));
        p->setBrush(bodyBorder);
        p->drawRoundedRect(snapPhysRect(QRectF(cx - 18.0, screen.bottom() + 8.0, 36.0, 3.0), dpr),
                           Tokens::Radius::Xs * 0.5, Tokens::Radius::Xs * 0.5);
      }

      p->restore();
    }
  }

protected:
  void itemChange(ItemChange change, const ItemChangeData& value) override {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) update();
  }

  void mousePressEvent(QMouseEvent* ev) override {
    const QPointF pt = ev->position();
    for (int i = static_cast<int>(m_hitRects.size()) - 1; i >= 0; --i) {
      if (!m_hitRects[static_cast<std::size_t>(i)].contains(pt)) continue;
      m_selected = i;
      if (m_onSelect) m_onSelect(m_selected);
      if (m_mons.size() > 1 && i < static_cast<int>(m_mons.size()) &&
          !m_mons[static_cast<std::size_t>(i)].disabled) {
        m_dragIdx = i;
        m_dragStartPos = pt;
        m_dragOrigX = m_mons[static_cast<std::size_t>(i)].x;
        m_dragOrigY = m_mons[static_cast<std::size_t>(i)].y;
        m_dragMoved = false;
      }
      update();
      ev->accept();
      return;
    }
    ev->ignore();
  }

  void mouseMoveEvent(QMouseEvent* ev) override {
    if (m_dragIdx < 0 || static_cast<std::size_t>(m_dragIdx) >= m_mons.size() || m_scale <= 1e-6) {
      ev->ignore();
      return;
    }
    const QPointF deltaPx = ev->position() - m_dragStartPos;
    if (!m_dragMoved && std::hypot(deltaPx.x(), deltaPx.y()) < 3.0) {
      ev->accept();
      return;
    }
    m_dragMoved = true;

    const double rawX = static_cast<double>(m_dragOrigX) + deltaPx.x() / m_scale;
    const double rawY = static_cast<double>(m_dragOrigY) + deltaPx.y() / m_scale;
    const QSizeF dSize = monitorLogicalSize(m_mons[static_cast<std::size_t>(m_dragIdx)]);
    const double dw = dSize.width();
    const double dh = dSize.height();
    const double snapTol = std::max(40.0, 14.0 / m_scale);

    double bestX = rawX;
    double bestY = rawY;
    double bestDx = snapTol + 1.0;
    double bestDy = snapTol + 1.0;

    auto trySnapX = [&](double candidate) {
      const double diff = std::abs(rawX - candidate);
      if (diff <= snapTol && diff < bestDx) {
        bestDx = diff;
        bestX = candidate;
      }
    };
    auto trySnapY = [&](double candidate) {
      const double diff = std::abs(rawY - candidate);
      if (diff <= snapTol && diff < bestDy) {
        bestDy = diff;
        bestY = candidate;
      }
    };

    for (std::size_t j = 0; j < m_mons.size(); ++j) {
      if (static_cast<int>(j) == m_dragIdx || m_mons[j].disabled) continue;
      const auto& other = m_mons[j];
      const QSizeF oSize = monitorLogicalSize(other);
      const double ox = static_cast<double>(other.x);
      const double oy = static_cast<double>(other.y);
      const double ow = oSize.width();
      const double oh = oSize.height();

      trySnapX(ox + ow);
      trySnapX(ox - dw);
      trySnapX(ox);
      trySnapX(ox + ow - dw);
      trySnapX(ox + (ow - dw) * 0.5);

      trySnapY(oy + oh);
      trySnapY(oy - dh);
      trySnapY(oy);
      trySnapY(oy + oh - dh);
      trySnapY(oy + (oh - dh) * 0.5);
    }

    auto& dragged = m_mons[static_cast<std::size_t>(m_dragIdx)];
    dragged.x = static_cast<int>(std::lround(bestX));
    dragged.y = static_cast<int>(std::lround(bestY));
    update();
    ev->accept();
  }

  void mouseReleaseEvent(QMouseEvent* ev) override {
    if (m_dragIdx < 0) {
      ev->ignore();
      return;
    }
    const bool moved = m_dragMoved;
    m_dragIdx = -1;
    m_dragMoved = false;

    if (moved && m_mons.size() > 1) {
      int minX = std::numeric_limits<int>::max();
      int minY = std::numeric_limits<int>::max();
      for (const auto& mon : m_mons) {
        if (mon.disabled) continue;
        minX = std::min(minX, mon.x);
        minY = std::min(minY, mon.y);
      }
      if (minX != std::numeric_limits<int>::max() && minY != std::numeric_limits<int>::max()) {
        for (auto& mon : m_mons) {
          if (mon.disabled) continue;
          mon.x -= minX;
          mon.y -= minY;
        }
      }
      if (m_onArrangementChanged) m_onArrangementChanged(m_mons);
    }
    update();
    ev->accept();
  }

private:
  void computeViewport(const std::vector<MonitorInfo>& list, qreal w, qreal h) {
    qreal minX = std::numeric_limits<qreal>::max();
    qreal minY = std::numeric_limits<qreal>::max();
    qreal maxX = std::numeric_limits<qreal>::lowest();
    qreal maxY = std::numeric_limits<qreal>::lowest();

    for (const auto& m : list) {
      const QSizeF sz = monitorLogicalSize(m);
      minX = std::min<qreal>(minX, static_cast<qreal>(m.x));
      minY = std::min<qreal>(minY, static_cast<qreal>(m.y));
      maxX = std::max<qreal>(maxX, static_cast<qreal>(m.x) + sz.width());
      maxY = std::max<qreal>(maxY, static_cast<qreal>(m.y) + sz.height());
    }

    const qreal worldW = std::max<qreal>(1.0, maxX - minX);
    const qreal worldH = std::max<qreal>(1.0, maxY - minY);
    const qreal padX = Tokens::Space::Xl;
    const qreal padTop = Tokens::Space::Lg;
    const qreal padBot = Tokens::Space::Xxl;
    const qreal availW = std::max<qreal>(40.0, w - padX * 2.0);
    const qreal availH = std::max<qreal>(40.0, h - padTop - padBot);

    qreal fitScale = std::min(availW / worldW, availH / worldH);
    const qreal maxSingleH = 96.0;
    if (list.size() == 1) {
      fitScale = std::min(fitScale, maxSingleH / worldH);
    }
    m_scale = std::max<qreal>(0.01, fitScale);

    const qreal contentW = worldW * m_scale;
    const qreal contentH = worldH * m_scale;
    m_originX = (w - contentW) * 0.5 - minX * m_scale;
    m_originY = padTop + (availH - contentH) * 0.5 - minY * m_scale;
  }

  std::vector<MonitorInfo> m_mons;
  std::vector<QRectF> m_hitRects;
  int m_selected = 0;
  int m_dragIdx = -1;
  QPointF m_dragStartPos;
  int m_dragOrigX = 0;
  int m_dragOrigY = 0;
  bool m_dragMoved = false;
  qreal m_scale = 0.05;
  qreal m_originX = 0.0;
  qreal m_originY = 0.0;
  std::function<void(int)> m_onSelect;
  std::function<void(const std::vector<MonitorInfo>&)> m_onArrangementChanged;
};

void addDisplayPreviewBanner(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* previewBanner = lerp::kit::ui::Banner()
                            .icon(IconId::Monitor)
                            .tone(MessageTone::Warning)
                            .buttonLabel(QStringLiteral("Keep Changes"))
                            .dismissible(true)
                            .revealed(false)
                            .onButtonClicked([be]() { be->confirmDisplayPreview(); })
                            .onDismissed([be]() { be->cancelDisplayPreview(); })
                            .get();
  root->addChild(previewBanner, 0.0);

  QPointer<Banner> safeBanner(previewBanner);
  QObject::connect(be, &SettingsBackend::displayPreviewChanged, ctx.pageScope,
                   [safeBanner](bool active, int secondsLeft, const QString&) {
                     if (!safeBanner) return;
                     if (active) {
                       safeBanner->setTitle(
                           QStringLiteral("Keep these display settings? Reverting in %1 s.")
                               .arg(std::max(1, secondsLeft)));
                       safeBanner->setRevealed(true);
                     } else {
                       safeBanner->setRevealed(false);
                     }
                   });
  if (const QVariantMap st = be->displayPreviewStatus(); st.value(QStringLiteral("active")).toBool()) {
    previewBanner->setTitle(
        QStringLiteral("Keep these display settings? Reverting in %1 s.")
            .arg(std::max(1, st.value(QStringLiteral("secondsLeft"), 15).toInt())));
    previewBanner->setRevealed(true);
  }
}

} // namespace

// Displays Page
void buildDisplaysPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* bright = be->brightness();
  auto selectedIdx = std::make_shared<int>(0);
  auto editedMonitors = std::make_shared<std::vector<MonitorInfo>>();
  auto syncingControls = std::make_shared<bool>(false);

  addDisplayPreviewBanner(root, ctx);

  auto* stage = new MonitorTopologyCanvas();
  Label* footTitle = nullptr;
  Label* footSpec = nullptr;
  auto* applyBtn = makeActionButton(
      QStringLiteral("Apply Arrangement"), ButtonVariant::Primary, {}, Tokens::ControlSize::Sm);

  auto* applyBar = lerp::kit::ui::HStack()
                       .padding(Tokens::Space::Xs, Tokens::Space::None)
                       .spacing(Tokens::Space::Sm)
                       .align(FlexAlign::Center)
                       .children(
                           lerp::kit::ui::Text(QStringLiteral("Drag displays to arrange, then apply changes"))
                               .fontSize(Tokens::Type::Label)
                               .color(ColorRole::TextMuted)
                               .grow(1.0),
                           lerp::kit::ui::Child(applyBtn, 0.0))
                       .get();
  applyBar->setVisibleInLayout(false);

  QPointer<FlexItem> safeApplyBar(applyBar);
  applyBtn->setOnClick([be, editedMonitors, safeApplyBar]() {
    if (editedMonitors->empty()) return;
    be->applyMonitorArrangement(*editedMonitors);
    if (safeApplyBar) {
      safeApplyBar->setVisibleInLayout(false);
      relayoutAncestors(safeApplyBar);
    }
  });

  auto* topoBody = lerp::kit::ui::VStack()
                       .spacing(Tokens::Space::Sm)
                       .children(
                           lerp::kit::ui::Child(stage, 0.0),
                           lerp::kit::ui::Child(applyBar, 0.0),
                           lerp::kit::ui::Divider(false),
                           lerp::kit::ui::HStack()
                               .padding(Tokens::Space::Xs, Tokens::Space::None)
                               .align(FlexAlign::Center)
                               .children(
                                   lerp::kit::ui::Text(QStringLiteral("Primary Display"))
                                       .font(Tokens::Type::BodySm, QFont::Medium)
                                       .color(ColorRole::Text)
                                       .ref(footTitle)
                                       .grow(1.0),
                                   lerp::kit::ui::Text(QStringLiteral(""))
                                       .fontSize(Tokens::Type::Label)
                                       .color(ColorRole::TextMuted)
                                       .align(TextAlign::End)
                                       .ref(footSpec)))
                       .get();
  makeContentCard(root, topoBody);

  auto currentMonitor = [be, selectedIdx]() -> const MonitorInfo* {
    const auto& mons = be->monitors();
    if (mons.empty()) return nullptr;
    return &mons[static_cast<std::size_t>(std::clamp(*selectedIdx, 0, static_cast<int>(mons.size()) - 1))];
  };

  auto bestHzForResolution = [](const MonitorInfo& m, int rw, int rh) -> double {
    const QString prefix = QStringLiteral("%1x%2@").arg(rw).arg(rh);
    double best = 0.0;
    double bestDiff = 1e9;
    for (const QString& mode : m.availableModes) {
      if (!mode.startsWith(prefix)) continue;
      QString hzStr = mode.mid(prefix.size());
      hzStr.remove(QStringLiteral("Hz"), Qt::CaseInsensitive);
      bool ok = false;
      const double hz = hzStr.toDouble(&ok);
      if (!ok || hz < 20.0) continue;
      const double diff = std::abs(hz - m.refreshRate);
      if (best <= 0.0 || diff < bestDiff) {
        best = hz;
        bestDiff = diff;
      }
    }
    return best > 0.0 ? best : m.refreshRate;
  };

  // Multi-monitor enable switch in its own conditional group to avoid stray dividers.
  auto* enableGroup = makeGroup(root);
  enableGroup->setVisibleInLayout(false);
  auto* enableSwitch = addSwitchRow(
      enableGroup, QStringLiteral("Enable Display"),
      QStringLiteral("Turn this display output on or off"), true, {}, IconId::Power);

  QPointer<SwitchRow> safeEnableSwitch(enableSwitch);
  enableSwitch->setOnToggled(
      [be, currentMonitor, syncingControls, safeEnableSwitch, toast = ctx.showToast](bool on) {
        if (*syncingControls) return;
        const auto* m = currentMonitor();
        if (!m) return;
        if (!on) {
          int otherEnabled = 0;
          for (const auto& mon : be->monitors()) {
            if (!mon.disabled && mon.name != m->name) ++otherEnabled;
          }
          if (otherEnabled == 0) {
            *syncingControls = true;
            if (safeEnableSwitch) safeEnableSwitch->setChecked(true);
            *syncingControls = false;
            if (toast) toast(QStringLiteral("At least one display must remain enabled"));
            return;
          }
        }
        be->applyMonitorConfig(*m, m->width, m->height, m->refreshRate, m->scale, m->transform,
                               m->x, m->y, m->vrr, m->bitdepth, !on, m->mirror);
      });

  // Configuration Group
  auto* cfgGroup = makeGroup(root, QStringLiteral("Configuration"));

  auto resTargets = std::make_shared<std::vector<std::pair<int, int>>>();
  auto* resCombo = addComboRow(
      cfgGroup, QStringLiteral("Resolution"), {},
      {QStringLiteral("Detecting…")}, 0,
      [be, currentMonitor, resTargets, bestHzForResolution, syncingControls](int idx) {
        if (*syncingControls) return;
        const auto* m = currentMonitor();
        if (!m || idx < 0 || idx >= static_cast<int>(resTargets->size())) return;
        const auto [rw, rh] = (*resTargets)[static_cast<std::size_t>(idx)];
        be->applyMonitorConfig(*m, rw, rh, bestHzForResolution(*m, rw, rh), m->scale, m->transform);
      },
      IconId::Monitor);

  auto hzTargets = std::make_shared<std::vector<double>>();
  auto* hzCombo = addComboRow(
      cfgGroup, QStringLiteral("Refresh rate"), {},
      {QStringLiteral("60 Hz")}, 0,
      [be, currentMonitor, hzTargets, syncingControls](int idx) {
        if (*syncingControls) return;
        const auto* m = currentMonitor();
        if (!m || idx < 0 || idx >= static_cast<int>(hzTargets->size())) return;
        be->applyMonitorConfig(*m, m->width, m->height,
                               (*hzTargets)[static_cast<std::size_t>(idx)], m->scale, m->transform);
      },
      IconId::Activity);

  static const std::vector<double> kDefaultScales = {1.0, 1.25, 1.5, 1.75, 2.0};
  auto scaleTargets = std::make_shared<std::vector<double>>(kDefaultScales);
  const std::vector<QString> initialScaleLabels = {
      QStringLiteral("100%"), QStringLiteral("125%"), QStringLiteral("150%"),
      QStringLiteral("175%"), QStringLiteral("200%"),
  };
  auto* scaleCombo = addComboRow(
      cfgGroup, QStringLiteral("Display scale"), {},
      initialScaleLabels, 0,
      [be, currentMonitor, scaleTargets, syncingControls](int idx) {
        if (*syncingControls) return;
        const auto* m = currentMonitor();
        if (!m || idx < 0 || idx >= static_cast<int>(scaleTargets->size())) return;
        be->applyMonitorConfig(*m, m->width, m->height, m->refreshRate,
                               (*scaleTargets)[static_cast<std::size_t>(idx)], m->transform);
      },
      IconId::ZoomIn);

  auto* hdrSwitch = addSwitchRow(
      cfgGroup, QStringLiteral("HDR (10-bit Color)"),
      QStringLiteral("Use 10-bit color depth on supported displays"), false,
      [be, currentMonitor, syncingControls](bool on) {
        if (*syncingControls) return;
        const auto* m = currentMonitor();
        if (!m) return;
        be->applyMonitorConfig(*m, m->width, m->height, m->refreshRate, m->scale, m->transform,
                               m->x, m->y, m->vrr, on ? 10 : 8, m->disabled, m->mirror);
      },
      IconId::Contrast);

  const std::vector<QString> vrrLabels = {
      QStringLiteral("Off"),
      QStringLiteral("On"),
      QStringLiteral("Fullscreen Only"),
  };
  auto* vrrCombo = addComboRow(
      cfgGroup, QStringLiteral("Variable Refresh Rate (VRR)"),
      QStringLiteral("Reduce screen tearing by synchronizing display refresh rate"),
      vrrLabels, 0,
      [be, currentMonitor, syncingControls](int idx) {
        if (*syncingControls) return;
        const auto* m = currentMonitor();
        if (!m) return;
        const int vrr = std::clamp(idx, 0, 2);
        be->applyMonitorConfig(*m, m->width, m->height, m->refreshRate, m->scale, m->transform,
                               m->x, m->y, vrr, m->bitdepth, m->disabled, m->mirror);
      },
      IconId::Activity);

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
    QPointer<SliderRow> safeDdc(ddcRow);
    QObject::connect(be, &SettingsBackend::ddcBrightnessReady, ctx.pageScope,
                     [safeDdc](int pct) {
                       if (safeDdc) safeDdc->setValue(pct);
                     });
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
                         be->monitors()[static_cast<std::size_t>(
                                            std::min(*selectedIdx, static_cast<int>(be->monitors().size()) - 1))]
                             .name);
              }
              nav(QStringLiteral("display-monitor"), p);
            });

  addNavRow(cfgGroup, QStringLiteral("Color Management"),
            QStringLiteral("Manage display and device ICC color profiles"), {},
            IconId::Palette,
            [nav = ctx.navigate]() { nav(QStringLiteral("color"), {}); });

  // Night Light Group
  auto& sys = be->settings().system();
  auto* nightGroup = makeGroup(root, QStringLiteral("Night Light"));
  const bool nightOn = sys.nightOn.get();

  auto tempHandle = std::make_shared<SliderHandle>();
  nightGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Night light"))
          .subtitle(QStringLiteral("Shift display colors warmer in the evening"))
          .icon(IconId::Moon, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.nightOn, ctx.pageScope))
          .get());

  auto nightTempBind = SettingsCore::bindDoubleDebounced(sys.nightTemp, ctx.pageScope);
  const int curTemp = std::clamp(static_cast<int>(std::lround(nightTempBind.peek())), 2500, 6000);
  *tempHandle = addFormattedSliderRow(
      nightGroup, QStringLiteral("Color temperature"), {},
      2500, 6000, 100, curTemp,
      [](double v) { return QStringLiteral("%1 K").arg(static_cast<int>(std::lround(v / 100.0)) * 100); },
      [nightTempBind](double v) {
        nightTempBind.set(static_cast<double>(static_cast<int>(std::lround(v / 100.0)) * 100));
      },
      QStringLiteral("Warm"), QStringLiteral("Neutral"), nightOn);
  sys.nightOn.observe(ctx.pageScope, [tempHandle](bool on) { tempHandle->setEnabled(on); });
  nightTempBind.observe(ctx.pageScope, [tempHandle](const double& temp) {
    tempHandle->setValue(std::clamp(temp, 2500.0, 6000.0));
  }, false);

  static const std::vector<QString> kScheduleKeys = {
      QStringLiteral("manual"),
      QStringLiteral("sunset"),
      QStringLiteral("custom"),
  };
  const std::vector<QString> scheduleLabels = {
      QStringLiteral("Manual"),
      QStringLiteral("Sunset to Sunrise"),
      QStringLiteral("Custom Hours"),
  };
  auto scheduleIndexFor = [](const QString& val) -> int {
    for (int i = 0; i < static_cast<int>(kScheduleKeys.size()); ++i) {
      if (val.compare(kScheduleKeys[static_cast<std::size_t>(i)], Qt::CaseInsensitive) == 0) {
        return i;
      }
    }
    return 0;
  };

  auto* schedCombo = addComboRow(
      nightGroup, QStringLiteral("Schedule"),
      QStringLiteral("Automatically toggle Night Light on a schedule"),
      scheduleLabels, scheduleIndexFor(sys.nightSchedule.get()),
      [&sys](int idx) {
        if (idx >= 0 && idx < static_cast<int>(kScheduleKeys.size())) {
          sys.nightSchedule.set(kScheduleKeys[static_cast<std::size_t>(idx)]);
        }
      },
      IconId::Clock);

  const bool isCustomSchedule = sys.nightSchedule.get().compare(QLatin1String("custom"), Qt::CaseInsensitive) == 0;
  auto* startHourRow = lerp::kit::ui::SpinRow(QStringLiteral("Start Hour"))
                           .subtitle(QStringLiteral("Hour to begin warm color temperature"))
                           .range(0, 23)
                           .step(1)
                           .decimals(0)
                           .unitSuffix(QStringLiteral(":00"))
                           .enabled(isCustomSchedule)
                           .bindValue(SettingsCore::bindDouble(sys.nightStartHour, ctx.pageScope))
                           .get();
  nightGroup->addRow(startHourRow);

  auto* endHourRow = lerp::kit::ui::SpinRow(QStringLiteral("End Hour"))
                         .subtitle(QStringLiteral("Hour to return to neutral color temperature"))
                         .range(0, 23)
                         .step(1)
                         .decimals(0)
                         .unitSuffix(QStringLiteral(":00"))
                         .enabled(isCustomSchedule)
                         .bindValue(SettingsCore::bindDouble(sys.nightEndHour, ctx.pageScope))
                         .get();
  nightGroup->addRow(endHourRow);

  QPointer<ComboRow> safeSchedCombo(schedCombo);
  QPointer<SpinRow> safeStartHour(startHourRow);
  QPointer<SpinRow> safeEndHour(endHourRow);
  sys.nightSchedule.observe(ctx.pageScope, [safeSchedCombo, safeStartHour, safeEndHour, scheduleIndexFor](const QString& val) {
    const int idx = scheduleIndexFor(val);
    if (safeSchedCombo && safeSchedCombo->selectedIndex() != idx) {
      safeSchedCombo->setSelectedIndex(idx);
    }
    const bool custom = (idx == 2);
    if (safeStartHour) safeStartHour->setEnabled(custom);
    if (safeEndHour) safeEndHour->setEnabled(custom);
  }, false);

  QPointer<Label> safeFootTitle(footTitle);
  QPointer<Label> safeFootSpec(footSpec);
  QPointer<ComboRow> safeResCombo(resCombo);
  QPointer<ComboRow> safeHzCombo(hzCombo);
  QPointer<ComboRow> safeScaleCombo(scaleCombo);
  QPointer<SwitchRow> safeHdrSwitch(hdrSwitch);
  QPointer<ComboRow> safeVrrCombo(vrrCombo);
  QPointer<PreferencesGroup> safeEnableGroup(enableGroup);
  QPointer<MonitorTopologyCanvas> safeStage(stage);

  auto syncSelectedMonitor = [be, selectedIdx, syncingControls, safeFootTitle, safeFootSpec,
                              safeResCombo, resTargets, safeHzCombo, hzTargets,
                              safeScaleCombo, scaleTargets, safeHdrSwitch, safeVrrCombo,
                              safeEnableGroup, safeEnableSwitch]() {
    const auto& mons = be->monitors();
    if (mons.empty()) return;
    *selectedIdx = std::clamp(*selectedIdx, 0, static_cast<int>(mons.size()) - 1);
    const auto& sm = mons[static_cast<std::size_t>(*selectedIdx)];

    *syncingControls = true;

    if (safeFootTitle) safeFootTitle->setText(shortDisplayTitle(sm));
    if (safeFootSpec) {
      safeFootSpec->setText(QStringLiteral("%1 · %2 × %3 · %4 Hz")
                                .arg(sm.name)
                                .arg(sm.width)
                                .arg(sm.height)
                                .arg(static_cast<int>(std::lround(sm.refreshRate))));
    }

    if (safeEnableGroup) {
      const bool multi = mons.size() > 1;
      safeEnableGroup->setVisibleInLayout(multi);
      if (safeEnableSwitch) safeEnableSwitch->setChecked(!sm.disabled);
      relayoutAncestors(safeEnableGroup);
    }

    if (safeHdrSwitch) safeHdrSwitch->setChecked(sm.bitdepth == 10);
    if (safeVrrCombo) safeVrrCombo->setSelectedIndex(std::clamp(sm.vrr, 0, 2));

    resTargets->clear();
    static const QRegularExpression kModeRe(QStringLiteral("^(\\d+)x(\\d+)@"));
    for (const QString& mode : sm.availableModes) {
      const auto match = kModeRe.match(mode);
      if (!match.hasMatch()) continue;
      const int mw = match.captured(1).toInt();
      const int mh = match.captured(2).toInt();
      if (mw <= 0 || mh <= 0) continue;
      const std::pair<int, int> pair{mw, mh};
      if (std::find(resTargets->begin(), resTargets->end(), pair) == resTargets->end()) {
        resTargets->push_back(pair);
      }
    }
    if (std::find(resTargets->begin(), resTargets->end(), std::pair<int, int>{sm.width, sm.height}) == resTargets->end()) {
      resTargets->push_back({sm.width, sm.height});
    }
    std::sort(resTargets->begin(), resTargets->end(), [](const auto& a, const auto& b) {
      const long long pa = 1LL * a.first * a.second;
      const long long pb = 1LL * b.first * b.second;
      if (pa != pb) return pa > pb;
      return a.first > b.first;
    });
    std::vector<QString> resOpts;
    resOpts.reserve(resTargets->size());
    int activeResIdx = 0;
    for (int k = 0; k < static_cast<int>(resTargets->size()); ++k) {
      const auto [rw, rh] = (*resTargets)[static_cast<std::size_t>(k)];
      if (rw == sm.width && rh == sm.height) activeResIdx = k;
      resOpts.push_back(k == 0 ? QStringLiteral("%1 × %2 (Native)").arg(rw).arg(rh)
                               : QStringLiteral("%1 × %2").arg(rw).arg(rh));
    }
    if (safeResCombo) {
      safeResCombo->setOptions(resOpts);
      safeResCombo->setSelectedIndex(activeResIdx);
    }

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
      if (d < bestHzDiff) {
        bestHzDiff = d;
        bestHz = k;
      }
    }
    if (safeHzCombo) {
      safeHzCombo->setOptions(hzOpts);
      safeHzCombo->setSelectedIndex(bestHz);
    }

    scaleTargets->clear();
    if (!sm.availableScales.empty()) {
      static constexpr double kPreferred[] = {1.0, 1.2, 1.25, 1.3333334, 1.5, 1.6, 1.6666666, 1.75, 1.875, 2.0, 2.5, 3.0};
      for (double pref : kPreferred) {
        for (double avail : sm.availableScales) {
          if (std::abs(avail - pref) < 0.005) {
            scaleTargets->push_back(avail);
            break;
          }
        }
      }
    }
    if (scaleTargets->empty()) {
      *scaleTargets = kDefaultScales;
    }
    if (sm.scale > 0.0) {
      bool hasCur = false;
      for (double s : *scaleTargets) {
        if (std::abs(s - sm.scale) < 0.005) {
          hasCur = true;
          break;
        }
      }
      if (!hasCur) {
        scaleTargets->push_back(sm.scale);
        std::sort(scaleTargets->begin(), scaleTargets->end());
      }
    }
    std::vector<QString> scaleOpts;
    scaleOpts.reserve(scaleTargets->size());
    int best = 0;
    double bestDiff = 99.0;
    for (int k = 0; k < static_cast<int>(scaleTargets->size()); ++k) {
      const double sv = (*scaleTargets)[static_cast<std::size_t>(k)];
      scaleOpts.push_back(QStringLiteral("%1%").arg(static_cast<int>(std::lround(sv * 100.0))));
      const double d = std::abs(sv - sm.scale);
      if (d < bestDiff) {
        bestDiff = d;
        best = k;
      }
    }
    if (safeScaleCombo) {
      safeScaleCombo->setOptions(scaleOpts);
      safeScaleCombo->setSelectedIndex(best);
    }

    *syncingControls = false;
  };

  stage->setOnSelect([selectedIdx, syncSelectedMonitor](int i) {
    *selectedIdx = i;
    syncSelectedMonitor();
  });

  stage->setOnArrangementChanged([editedMonitors, safeApplyBar](const std::vector<MonitorInfo>& updated) {
    *editedMonitors = updated;
    if (safeApplyBar) {
      safeApplyBar->setVisibleInLayout(true);
      relayoutAncestors(safeApplyBar);
    }
  });

  auto rebuildMonitors = [be, safeStage, selectedIdx, editedMonitors, safeApplyBar, syncSelectedMonitor]() {
    const auto& mons = be->monitors();
    if (!mons.empty()) *selectedIdx = std::clamp(*selectedIdx, 0, static_cast<int>(mons.size()) - 1);
    *editedMonitors = mons;
    if (safeApplyBar) {
      safeApplyBar->setVisibleInLayout(false);
      relayoutAncestors(safeApplyBar);
    }
    if (safeStage) safeStage->setMonitors(mons, *selectedIdx);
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
  auto monPtr = std::make_shared<MonitorInfo>(mons[static_cast<std::size_t>(idx)]);
  const QString targetName = monPtr->name;

  addDisplayPreviewBanner(root, ctx);

  auto* g1 = makeGroup(root, QStringLiteral("Orientation"));
  const std::vector<QString> rots = {
      QStringLiteral("Standard (0°)"), QStringLiteral("90° Counter-clockwise"),
      QStringLiteral("180° Flipped"), QStringLiteral("270° Clockwise"),
  };
  auto* rotCombo = addComboRow(
      g1, QStringLiteral("Rotation"), QStringLiteral("Rotate the desktop orientation on this output"),
      rots, std::clamp(monPtr->transform, 0, 3),
      [be, monPtr](int t) {
        be->applyMonitorConfig(*monPtr, monPtr->width, monPtr->height, monPtr->refreshRate, monPtr->scale, t);
      },
      IconId::Monitor);

  auto posX = std::make_shared<int>(std::clamp(monPtr->x, -7680, 7680));
  auto posY = std::make_shared<int>(std::clamp(monPtr->y, -7680, 7680));

  auto* posGroup = makeGroup(root, QStringLiteral("Position"));
  auto* xSpin = lerp::kit::ui::SpinRow(QStringLiteral("X Position"))
                    .subtitle(QStringLiteral("Horizontal logical offset in the desktop workspace"))
                    .range(-7680, 7680)
                    .step(10)
                    .decimals(0)
                    .unitSuffix(QStringLiteral(" px"))
                    .value(static_cast<double>(*posX))
                    .onValueChanged([posX](double v) { *posX = static_cast<int>(std::lround(v)); })
                    .get();
  posGroup->addRow(xSpin);

  auto* ySpin = lerp::kit::ui::SpinRow(QStringLiteral("Y Position"))
                    .subtitle(QStringLiteral("Vertical logical offset in the desktop workspace"))
                    .range(-7680, 7680)
                    .step(10)
                    .decimals(0)
                    .unitSuffix(QStringLiteral(" px"))
                    .value(static_cast<double>(*posY))
                    .onValueChanged([posY](double v) { *posY = static_cast<int>(std::lround(v)); })
                    .get();
  posGroup->addRow(ySpin);

  addActionRow(
      posGroup, QStringLiteral("Workspace coordinates"),
      QStringLiteral("Apply the updated X and Y coordinates for this display"),
      makeActionButton(
          QStringLiteral("Apply Position"), ButtonVariant::Primary,
          [be, monPtr, posX, posY]() {
            be->applyMonitorConfig(*monPtr, monPtr->width, monPtr->height, monPtr->refreshRate,
                                   monPtr->scale, monPtr->transform, *posX, *posY,
                                   monPtr->vrr, monPtr->bitdepth, monPtr->disabled, monPtr->mirror);
          },
          Tokens::ControlSize::Sm));

  auto* g2 = makeGroup(root, QStringLiteral("Output Specifications"));
  addValueRow(g2, QStringLiteral("Connector"), monPtr->name);
  addValueRow(g2, QStringLiteral("Model"), shortDisplayTitle(*monPtr));
  addValueRow(g2, QStringLiteral("Native resolution"),
              QStringLiteral("%1 × %2").arg(monPtr->width).arg(monPtr->height));
  addValueRow(g2, QStringLiteral("Refresh rate"),
              QStringLiteral("%1 Hz").arg(static_cast<int>(std::lround(monPtr->refreshRate))));
  addValueRow(g2, QStringLiteral("Scale factor"),
              QStringLiteral("%1%").arg(static_cast<int>(std::lround(monPtr->scale * 100.0))));

  QPointer<ComboRow> safeRot(rotCombo);
  QPointer<SpinRow> safeX(xSpin);
  QPointer<SpinRow> safeY(ySpin);
  QObject::connect(be, &SettingsBackend::monitorsReady, ctx.pageScope,
                   [be, targetName, monPtr, posX, posY, safeRot, safeX, safeY]() {
                     for (const auto& live : be->monitors()) {
                       if (live.name != targetName) continue;
                       *monPtr = live;
                       *posX = std::clamp(live.x, -7680, 7680);
                       *posY = std::clamp(live.y, -7680, 7680);
                       if (safeRot) safeRot->setSelectedIndex(std::clamp(live.transform, 0, 3));
                       if (safeX) safeX->setValue(static_cast<double>(*posX));
                       if (safeY) safeY->setValue(static_cast<double>(*posY));
                       break;
                     }
                   });
}

// Sound Page
void buildSoundPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* audio = be->audio();
  auto& sys = be->settings().system();

  QPointer<Window> safeWin(ctx.win);
  auto* testSpeakersBtn = makeActionButton(
      QStringLiteral("Test Speakers…"), ButtonVariant::Utility,
      [be, safeWin]() {
        if (!safeWin) return;
        auto* channelRow = lerp::kit::ui::HStack()
                               .spacing(Tokens::Space::Sm)
                               .justify(FlexJustify::Center)
                               .children(
                                   lerp::kit::ui::Button(QStringLiteral("Left"))
                                       .icon(IconId::Volume)
                                       .variant(ButtonVariant::Secondary)
                                       .radius(Tokens::Radius::Md)
                                       .controlHeight(Tokens::ControlSize::Md)
                                       .onClick([be]() { be->playTestSound(QStringLiteral("left")); })
                                       .grow(1.0),
                                   lerp::kit::ui::Button(QStringLiteral("Right"))
                                       .icon(IconId::Volume)
                                       .variant(ButtonVariant::Secondary)
                                       .radius(Tokens::Radius::Md)
                                       .controlHeight(Tokens::ControlSize::Md)
                                       .onClick([be]() { be->playTestSound(QStringLiteral("right")); })
                                       .grow(1.0),
                                   lerp::kit::ui::Button(QStringLiteral("Both"))
                                       .icon(IconId::Speaker)
                                       .variant(ButtonVariant::Primary)
                                       .radius(Tokens::Radius::Md)
                                       .controlHeight(Tokens::ControlSize::Md)
                                       .onClick([be]() { be->playTestSound(QStringLiteral("both")); })
                                       .grow(1.0))
                               .get();

        showAlertDialog(safeWin, {
            .icon = IconId::Speaker,
            .heading = QStringLiteral("Test Speakers"),
            .body = QStringLiteral("Play a test tone on each audio channel to verify speaker output."),
            .extraChild = channelRow,
            .responses = {
                {QStringLiteral("close"), QStringLiteral("Close"), RowTone::Default, true},
            },
            .onResponse = {},
        });
      },
      Tokens::ControlSize::Sm);

  auto* outGroup = makeGroup(root, QStringLiteral("Output"), testSpeakersBtn);
  auto sinkNames = std::make_shared<QStringList>();
  auto* outCombo = addComboRow(outGroup, QStringLiteral("Output device"), {},
                               {QStringLiteral("Default Output")}, 0,
                               [be, sinkNames](int idx) {
                                 if (idx >= 0 && idx < sinkNames->size()) {
                                   be->setDefaultAudioNodeAsync((*sinkNames)[idx], false);
                                 }
                               },
                               IconId::Speaker);

  auto mutedPtr = std::make_shared<bool>(false);
  auto* muteBtn = makeIconButton(IconId::Volume, {}, Tokens::ControlSize::Sm, Tokens::Type::TitleSm, ButtonVariant::Ghost);
  QPointer<Button> safeMuteBtn(muteBtn);
  muteBtn->setOnClick([be, safeMuteBtn, mutedPtr]() {
    *mutedPtr = !*mutedPtr;
    be->setOutputMuted(*mutedPtr);
    if (safeMuteBtn) safeMuteBtn->setIcon(*mutedPtr ? IconId::VolumeMute : IconId::Volume);
  });

  const double initMaxVol = sys.overamplification.get() ? 150.0 : 100.0;
  auto* outVolRow = addNativeSliderRow(
      outGroup, QStringLiteral("Output volume"), {},
      0.0, initMaxVol, 1.0, 70.0, QStringLiteral("%"), 0,
      [be](double v) { be->setOutputVolumePercent(static_cast<int>(std::lround(v))); });
  outVolRow->addPrefix(muteBtn);

  outGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Overamplification"))
          .subtitle(QStringLiteral("Allow volume above 100%"))
          .icon(IconId::Volume, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.overamplification, ctx.pageScope))
          .get());

  QPointer<SliderRow> safeOutVolRow(outVolRow);
  QPointer<SettingsBackend> safeBe(be);
  sys.overamplification.observe(ctx.pageScope, [safeBe, safeOutVolRow](bool allowBoost) {
    if (!safeOutVolRow) return;
    const double prevVol = safeOutVolRow->value();
    const double maxVol = allowBoost ? 150.0 : 100.0;
    safeOutVolRow->setRange(0.0, maxVol);
    if (!allowBoost && prevVol > 100.0) {
      safeOutVolRow->setValue(100.0);
      if (safeBe) safeBe->setOutputVolumePercent(100);
    }
  }, false);

  auto balSlider = addFormattedSliderRow(
      outGroup, QStringLiteral("Balance"), {},
      -1.0, 1.0, 0.05, 0.0,
      [](double v) {
        if (std::abs(v) < 0.04) return QStringLiteral("Center");
        return v < 0 ? QStringLiteral("L %1%").arg(static_cast<int>(std::lround(-v * 100)))
                     : QStringLiteral("R %1%").arg(static_cast<int>(std::lround(v * 100)));
      },
      [be](double v) { be->setSinkBalanceAsync(v); }, QStringLiteral("Left"), QStringLiteral("Right"),
      true, IconId::Sliders);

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
      [be](double v) { be->setInputVolumePercent(static_cast<int>(std::lround(v))); },
      IconId::Mic);

  auto* soundsGroup = makeGroup(root, QStringLiteral("Sounds"));
  addNavRow(soundsGroup, QStringLiteral("Volume Levels"),
            QStringLiteral("Adjust per-application audio levels"), {},
            IconId::Sliders,
            [nav = ctx.navigate]() { nav(QStringLiteral("sound-levels"), {}); });

  Label* alertValLbl = nullptr;
  auto* alertRow = lerp::kit::ui::ActionRow(QStringLiteral("Alert Sound"))
                       .subtitle(QStringLiteral("Choose the sound played for system alerts"))
                       .icon(IconId::Bell, ColorRole::TextMuted)
                       .chevron(true)
                       .onActivated([nav = ctx.navigate]() { nav(QStringLiteral("sound-alerts"), {}); })
                       .get();
  alertValLbl = lerp::kit::ui::Text(formatAlertSoundValue(sys.alertSound.get()))
                    .fontSize(Tokens::Type::BodySm)
                    .color(ColorRole::TextSecondary)
                    .get();
  alertRow->addSuffix(alertValLbl);
  soundsGroup->addRow(alertRow);

  QPointer<Label> safeAlertLbl(alertValLbl);
  sys.alertSound.observe(ctx.pageScope, [safeAlertLbl](const QString& val) {
    if (safeAlertLbl) safeAlertLbl->setText(formatAlertSoundValue(val));
  }, false);

  soundsGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Play interface sound effects"))
          .subtitle(QStringLiteral("Subtle feedback for notifications, alerts, and system events"))
          .icon(IconId::Volume, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.uiSounds, ctx.pageScope))
          .get());

  QPointer<ComboRow> safeOutCombo(outCombo);
  QPointer<ComboRow> safeInCombo(inCombo);
  QPointer<SliderRow> safeInVol(inVol);

  auto applyAudioSnap = [be, safeOutCombo, safeInCombo, safeOutVolRow, safeMuteBtn, mutedPtr,
                         safeInVol, balSlider, sinkNames, srcNames](
                            const lerp::core::AudioStateInfo& snap) {
    if (!snap.available) return;
    const int maxOutPct = be->settings().system().overamplification.get() ? 150 : 100;
    std::vector<QString> sLabels;
    sinkNames->clear();
    int selSink = 0;
    bool foundSink = false;
    for (int i = 0; i < static_cast<int>(snap.outputs.size()); ++i) {
      const auto& s = snap.outputs[i];
      sLabels.push_back(s.description);
      sinkNames->push_back(s.name);
      if (s.isDefault || (!foundSink && !snap.sinkName.isEmpty() && s.name == snap.sinkName)) {
        selSink = i;
        foundSink = true;
        if (safeOutVolRow) {
          safeOutVolRow->setValue(std::clamp(static_cast<int>(std::lround(s.volume * 100.0)), 0, maxOutPct));
        }
        *mutedPtr = s.muted;
        if (safeMuteBtn) safeMuteBtn->setIcon(s.muted ? IconId::VolumeMute : IconId::Volume);
      }
    }
    if (safeOutCombo) {
      if (!sLabels.empty()) {
        safeOutCombo->setOptions(sLabels);
        safeOutCombo->setSelectedIndex(selSink);
      } else {
        safeOutCombo->setOptions({QStringLiteral("Default Output")});
        safeOutCombo->setSelectedIndex(0);
      }
    }

    std::vector<QString> inLabels;
    srcNames->clear();
    int selSrc = 0;
    bool foundSrc = false;
    for (int i = 0; i < static_cast<int>(snap.inputs.size()); ++i) {
      const auto& s = snap.inputs[i];
      inLabels.push_back(s.description);
      srcNames->push_back(s.name);
      if (s.isDefault || (!foundSrc && !snap.sourceName.isEmpty() && s.name == snap.sourceName)) {
        selSrc = i;
        foundSrc = true;
        if (safeInVol) {
          safeInVol->setValue(std::clamp(static_cast<int>(std::lround(s.volume * 100.0)), 0, 100));
        }
      }
    }
    if (safeInCombo) {
      if (!inLabels.empty()) {
        safeInCombo->setOptions(inLabels);
        safeInCombo->setSelectedIndex(selSrc);
      } else {
        safeInCombo->setOptions({QStringLiteral("Default Microphone")});
        safeInCombo->setSelectedIndex(0);
      }
    }

    balSlider.setValue(std::clamp(snap.balance, -1.0, 1.0));
  };

  QObject::connect(audio, &AudioBridge::soundStateReady, ctx.pageScope, applyAudioSnap);
  audio->refreshSoundInfo();
}

void buildSoundLevelsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* audio = be->audio();

  auto refreshAct = makeSpinnerAction(QStringLiteral("Refresh"));
  auto* headerRow = lerp::kit::ui::HStack()
                        .align(FlexAlign::Center)
                        .spacing(Tokens::Space::Sm)
                        .children(
                            lerp::kit::ui::Text(QStringLiteral("Active audio streams"))
                                .font(Tokens::Type::BodySm, QFont::Medium)
                                .color(ColorRole::TextMuted)
                                .grow(1.0),
                            lerp::kit::ui::Child(refreshAct.container, 0.0))
                        .get();
  root->addChild(headerRow, 0.0);

  auto* outGroup = makeGroup(root, QStringLiteral("Outputs"));
  auto* inGroup = makeGroup(root, QStringLiteral("Inputs"));
  inGroup->setVisibleInLayout(false);

  auto triggerRefresh = [audio, refreshAct]() {
    refreshAct.setBusy(true, QStringLiteral("Refreshing…"), QStringLiteral("Refresh"));
    audio->refreshAppStreams();
  };
  if (refreshAct.button) refreshAct.button->setOnClick(triggerRefresh);

  auto* emptyCard = makeStatusCard(
      root, IconId::Sliders, QStringLiteral("No active audio streams"),
      QStringLiteral("Applications currently playing or recording audio will appear here."),
      QStringLiteral("Refresh"), triggerRefresh);
  emptyCard->setVisibleInLayout(false);

  addLoadingRow(outGroup, QStringLiteral("Loading active audio streams…"));

  QPointer<PreferencesGroup> safeOutGroup(outGroup);
  QPointer<PreferencesGroup> safeInGroup(inGroup);
  QPointer<Card> safeEmptyCard(emptyCard);

  auto populateStreams = [be, safeOutGroup, safeInGroup, safeEmptyCard, refreshAct](
                             const QVector<lerp::core::AudioStreamInfo>& streams) {
    refreshAct.setBusy(false, QStringLiteral("Refreshing…"), QStringLiteral("Refresh"));
    if (!safeOutGroup || !safeInGroup || !safeEmptyCard) return;

    safeOutGroup->clearRows();
    safeInGroup->clearRows();

    const bool allowBoost = be->settings().system().overamplification.get();
    int outCount = 0;
    int inCount = 0;

    for (const auto& s : streams) {
      const QString title = !s.appName.isEmpty()
          ? s.appName
          : (!s.name.isEmpty() ? s.name : QStringLiteral("Application"));
      const QString subtitle = (!s.name.isEmpty() && s.name != title) ? s.name : QString();
      const int maxPct = (!s.isInput && allowBoost) ? 150 : 100;
      const int pct = std::clamp(static_cast<int>(std::lround(s.volume * 100.0)), 0, maxPct);

      auto mutedState = std::make_shared<bool>(s.muted);
      auto* muteBtn = makeIconButton(s.muted ? IconId::VolumeMute : IconId::Volume, {},
                                     Tokens::ControlSize::Sm, Tokens::Type::TitleSm, ButtonVariant::Ghost);
      QPointer<Button> safeMute(muteBtn);
      const quint32 streamIdx = s.index;
      const bool isInput = s.isInput;
      muteBtn->setOnClick([be, safeMute, mutedState, streamIdx, isInput]() {
        *mutedState = !*mutedState;
        be->setAppStreamMutedAsync(streamIdx, isInput, *mutedState);
        if (safeMute) safeMute->setIcon(*mutedState ? IconId::VolumeMute : IconId::Volume);
      });

      PreferencesGroup* targetGroup = isInput ? safeInGroup.data() : safeOutGroup.data();
      auto* row = addNativeSliderRow(
          targetGroup, title, subtitle,
          0.0, static_cast<double>(maxPct), 1.0, static_cast<double>(pct),
          QStringLiteral("%"), 0,
          [be, streamIdx, isInput](double v) {
            be->setAppStreamVolumeAsync(streamIdx, isInput, static_cast<int>(std::lround(v)));
          });
      row->addPrefix(muteBtn);

      if (isInput) ++inCount;
      else ++outCount;
    }

    const bool any = (outCount + inCount) > 0;
    safeEmptyCard->setVisibleInLayout(!any);
    safeOutGroup->setVisibleInLayout(outCount > 0);
    safeInGroup->setVisibleInLayout(inCount > 0);
    relayoutAncestors(safeOutGroup);
  };

  QObject::connect(audio, &AudioBridge::appStreamsReady, ctx.pageScope, populateStreams);
  be->settings().system().overamplification.observe(ctx.pageScope, [triggerRefresh](bool) {
    triggerRefresh();
  }, false);

  triggerRefresh();
}

void buildSoundAlertsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* audio = be->audio();
  auto& sys = be->settings().system();

  struct AlertOption {
    QString label;
    QString subtitle;
    QString path;
    bool isNone = false;
  };

  auto options = std::make_shared<std::vector<AlertOption>>();
  auto seenPaths = std::make_shared<QSet<QString>>();

  auto addOption = [options, seenPaths](const QString& label, const QString& path,
                                        bool isNone = false, const QString& subtitle = {}) {
    if (isNone) {
      options->push_back({label, subtitle, path, true});
      return;
    }
    if (path.isEmpty() || seenPaths->contains(path)) return;
    seenPaths->insert(path);
    options->push_back({label.isEmpty() ? formatAlertSoundValue(path) : label, subtitle, path, false});
  };

  options->push_back({QStringLiteral("Default"),
                      QStringLiteral("System default alert sound"),
                      QString(),
                      false});
  addOption(QStringLiteral("None"), QStringLiteral("none"), true,
            QStringLiteral("Mute system alert sounds"));

  const QString dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  const QStringList scanDirs = {
      dataHome + QStringLiteral("/sounds/lerp"),
      QStringLiteral("/usr/share/sounds/freedesktop/stereo"),
      QStringLiteral("/usr/share/sounds/gnome/default/alerts"),
  };
  const QVariantList scanned = AudioBridge::scanAlertSounds(scanDirs);
  for (const QVariant& item : scanned) {
    const auto info = lerp::core::AudioAlertSoundInfo::fromVariantMap(item.toMap());
    addOption(info.label, info.path);
  }
  const auto stateSounds = audio->soundState().sounds;
  for (const auto& info : stateSounds) {
    addOption(info.label, info.path);
  }

  auto* group = makeGroup(root, {}, nullptr,
                          QStringLiteral("Select a sound to preview and set as the system alert chime"));

  struct CheckEntry {
    QString value;
    QPointer<Icon> checkIcon;
  };
  auto checkEntries = std::make_shared<std::vector<CheckEntry>>();
  QPointer<PreferencesGroup> safeGroup(group);

  auto syncChecks = [checkEntries, safeGroup](const QString& activeVal) {
    const QString norm = activeVal.trimmed();
    for (const auto& entry : *checkEntries) {
      if (!entry.checkIcon) continue;
      const bool selected = (entry.value.compare(norm, Qt::CaseInsensitive) == 0);
      entry.checkIcon->setVisibleInLayout(selected);
    }
    relayoutAncestors(safeGroup);
  };

  auto populateRows = [be, &sys, safeGroup, options, checkEntries, syncChecks]() {
    if (!safeGroup) return;
    safeGroup->clearRows();
    checkEntries->clear();

    const QString currentVal = sys.alertSound.get().trimmed();
    for (const auto& opt : *options) {
      auto* checkIc = lerp::kit::ui::Icon(IconId::Check)
                          .iconSize(Tokens::Type::Title)
                          .color(ColorRole::Accent)
                          .get();
      const bool selected = (opt.path.compare(currentVal, Qt::CaseInsensitive) == 0);
      checkIc->setVisibleInLayout(selected);

      auto* row = lerp::kit::ui::ActionRow(opt.label)
                      .icon(opt.isNone ? IconId::BellOff : IconId::Bell, ColorRole::TextMuted)
                      .also([&](ActionRow* r) {
                        if (!opt.subtitle.isEmpty()) {
                          r->setSubtitle(opt.subtitle);
                        }
                        r->addSuffix(checkIc);
                      })
                      .onActivated([be, &sys, opt, syncChecks]() {
                        sys.alertSound.set(opt.path);
                        syncChecks(opt.path);
                        if (!opt.isNone) {
                          be->playTestSound(opt.path);
                        }
                      })
                      .get();
      safeGroup->addRow(row);
      checkEntries->push_back({opt.path, checkIc});
    }
    relayoutAncestors(safeGroup);
  };

  populateRows();

  sys.alertSound.observe(ctx.pageScope, [syncChecks](const QString& val) {
    syncChecks(val);
  }, false);

  QObject::connect(audio, &AudioBridge::soundStateReady, ctx.pageScope,
                   [addOption, options, populateRows](const lerp::core::AudioStateInfo& snap) {
                     const std::size_t before = options->size();
                     for (const auto& info : snap.sounds) {
                       addOption(info.label, info.path, false);
                     }
                     if (options->size() != before) populateRows();
                   });
  audio->refreshSoundInfo();
}

// Notifications Page
void buildNotificationsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& s = be->settings();

  auto* g1 = makeGroup(root, QStringLiteral("Alerts & Banners"));
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Enable notifications"))
          .subtitle(QStringLiteral("Show desktop banners and collect alerts in Notification Center"))
          .icon(IconId::Bell, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.notifications().notificationsEnabled, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Do Not Disturb"))
          .subtitle(QStringLiteral("Silence incoming banners and alerts while keeping history"))
          .icon(IconId::BellOff, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.notifications().notifDnd, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Lock Screen Notifications"))
          .subtitle(QStringLiteral("Show notification previews while the screen is locked"))
          .icon(IconId::Lock, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.notifications().lockScreenNotifications, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Notification sounds"))
          .subtitle(QStringLiteral("Play sound effects when alerts arrive"))
          .bindChecked(SettingsCore::bind(s.system().uiSounds, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Screenshot preview banner"))
          .subtitle(QStringLiteral("Show a preview banner after taking a screenshot"))
          .bindChecked(SettingsCore::bind(s.system().screenshotNotify, ctx.pageScope))
          .get());

  auto* g2 = makeGroup(root, QStringLiteral("Preview"));
  addActionRow(g2, QStringLiteral("Send test notification"),
               QStringLiteral("Preview banner layout and sound delivery"),
               makeActionButton(QStringLiteral("Send Test"), ButtonVariant::Utility, [toast = ctx.showToast]() {
                 QProcess::startDetached(QStringLiteral("notify-send"),
                                         {QStringLiteral("-a"), QStringLiteral("Settings"),
                                          QStringLiteral("Notifications Active"),
                                          QStringLiteral("Desktop banners are working properly.")});
                 if (toast) toast(QStringLiteral("Test notification sent"));
               }, Tokens::ControlSize::Sm),
               IconId::Bell);

  auto apps = std::make_shared<std::vector<InstalledAppInfo>>(be->installedApps());
  auto queryPtr = std::make_shared<QString>();
  auto* appSearch = lerp::kit::ui::SearchField(QStringLiteral("Filter applications…"))
                        .showNavigation(false)
                        .get();
  appSearch->setFixedWidth(kAppSearchWidth);

  auto* appsGroup = makeGroup(root, QStringLiteral("App Notifications"), appSearch,
                              QStringLiteral("Choose which installed applications can send notifications"));

  struct AppRowEntry {
    QString desktopId;
    QPointer<SwitchRow> row;
  };
  auto rowEntries = std::make_shared<std::vector<AppRowEntry>>();
  auto syncingApps = std::make_shared<bool>(false);
  QPointer<PreferencesGroup> safeAppsGroup(appsGroup);

  auto rebuildAppRows = [&s, apps, queryPtr, rowEntries, syncingApps, safeAppsGroup]() {
    if (!safeAppsGroup) return;
    safeAppsGroup->clearRows();
    rowEntries->clear();

    const QString needle = queryPtr->trimmed();
    const QStringList mutedList = s.notifications().mutedApps.get();
    const QSet<QString> mutedSet(mutedList.cbegin(), mutedList.cend());

    int shown = 0;
    int totalMatches = 0;
    for (const auto& app : *apps) {
      if (!needle.isEmpty() &&
          !app.name.contains(needle, Qt::CaseInsensitive) &&
          !app.comment.contains(needle, Qt::CaseInsensitive) &&
          !app.desktopId.contains(needle, Qt::CaseInsensitive)) {
        continue;
      }
      ++totalMatches;
      if (shown >= kMaxVisibleAppRows) continue;

      const QString desktopId = app.desktopId;
      const bool allowed = !mutedSet.contains(desktopId);
      const QString subtitle = !app.comment.isEmpty() ? app.comment : app.desktopId;

      auto* row = addSwitchRow(safeAppsGroup, app.name, subtitle, allowed,
                               [&s, desktopId, syncingApps](bool allow) {
                                 if (*syncingApps) return;
                                 QStringList next = s.notifications().mutedApps.get();
                                 if (allow) {
                                   next.removeAll(desktopId);
                                 } else if (!next.contains(desktopId)) {
                                   next.append(desktopId);
                                 }
                                 s.notifications().mutedApps.set(next);
                               });
      rowEntries->push_back({desktopId, row});
      ++shown;
    }

    if (totalMatches > kMaxVisibleAppRows) {
      addActionRow(
          safeAppsGroup,
          QStringLiteral("Showing %1 of %2 applications").arg(kMaxVisibleAppRows).arg(totalMatches),
          QStringLiteral("Use the search box to find more applications"),
          nullptr, IconId::Info);
    } else if (shown == 0) {
      addEmptyStatusRow(safeAppsGroup, IconId::Search,
                        apps->empty() ? QStringLiteral("No applications found")
                                      : QStringLiteral("No matching applications"),
                        apps->empty() ? QStringLiteral("Installed desktop applications will appear here.")
                                      : QStringLiteral("Try a different search term."));
    }
    relayoutAncestors(safeAppsGroup);
  };

  appSearch->setOnTextChanged([queryPtr, rebuildAppRows](const QString& text) {
    *queryPtr = text;
    rebuildAppRows();
  });

  s.notifications().mutedApps.observe(ctx.pageScope, [rowEntries, syncingApps](const QStringList& mutedList) {
    const QSet<QString> mutedSet(mutedList.cbegin(), mutedList.cend());
    *syncingApps = true;
    for (const auto& entry : *rowEntries) {
      if (entry.row) entry.row->setChecked(!mutedSet.contains(entry.desktopId));
    }
    *syncingApps = false;
  }, false);

  rebuildAppRows();
}

// Color Management Page
void buildColorPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  QPointer<QObject> safeScope(ctx.pageScope);

  auto refreshAct = makeSpinnerAction(QStringLiteral("Refresh"));
  auto* devGroup = makeGroup(root, QStringLiteral("Color Devices"), refreshAct.container,
                             QStringLiteral("Color-managed displays, printers, and imaging devices"));
  addLoadingRow(devGroup, QStringLiteral("Scanning color-managed devices…"));

  auto* emptyStatus = lerp::kit::ui::StatusPage(QStringLiteral("No color-managed devices found"))
                          .compact(true)
                          .icon(IconId::Palette, ColorRole::TextMuted)
                          .description(QStringLiteral(
                              "Ensure the colord service is running and a supported display or device is attached."))
                          .get();
  auto* emptyCard = makeContentCard(root, emptyStatus);
  emptyCard->setVisibleInLayout(false);

  QPointer<PreferencesGroup> safeDevGroup(devGroup);
  QPointer<Card> safeEmptyCard(emptyCard);

  auto loadDevices = std::make_shared<std::function<void()>>();
  *loadDevices = [be, safeScope, safeDevGroup, safeEmptyCard, refreshAct, toast = ctx.showToast]() {
    refreshAct.setBusy(true, QStringLiteral("Scanning…"), QStringLiteral("Refresh"));
    be->refreshColorDevicesAsync(
        [be, safeScope, safeDevGroup, safeEmptyCard, refreshAct, toast](
            const std::vector<ColorDeviceInfo>& devices) {
          if (!safeScope || !safeDevGroup || !safeEmptyCard) return;
          refreshAct.setBusy(false, QStringLiteral("Scanning…"), QStringLiteral("Refresh"));
          safeDevGroup->clearRows();

          if (devices.empty()) {
            safeDevGroup->setVisibleInLayout(false);
            safeEmptyCard->setVisibleInLayout(true);
            relayoutAncestors(safeEmptyCard);
            return;
          }

          safeEmptyCard->setVisibleInLayout(false);
          safeDevGroup->setVisibleInLayout(true);

          for (const auto& dev : devices) {
            const QString title = dev.model.isEmpty() ? dev.id : dev.model;
            const QString kindLabel = formatColorKind(dev.kind);
            const QString profileLabel = dev.activeProfile.isEmpty()
                ? QStringLiteral("No active ICC profile")
                : dev.activeProfile;
            const QString subtitle = QStringLiteral("%1 · %2").arg(kindLabel, profileLabel);

            auto* row = addSwitchRow(safeDevGroup, title, subtitle, dev.enabled, {}, iconForColorKind(dev.kind));
            QPointer<SwitchRow> safeRow(row);
            const QString devId = dev.id;
            row->setOnToggled([be, safeScope, safeRow, devId, toast](bool on) {
              be->setColorDeviceEnabledAsync(devId, on, [safeScope, safeRow, on, toast](bool ok) {
                if (!safeScope) return;
                if (!ok) {
                  if (safeRow) safeRow->setChecked(!on);
                  if (toast) toast(QStringLiteral("Failed to update color management state"));
                }
              });
            });
          }

          relayoutAncestors(safeDevGroup);
        });
  };

  if (refreshAct.button) {
    refreshAct.button->setOnClick([loadDevices]() { (*loadDevices)(); });
  }
  emptyStatus->setPrimaryAction(QStringLiteral("Refresh"), [loadDevices]() { (*loadDevices)(); });

  (*loadDevices)();
}

} // namespace lerp::settings
