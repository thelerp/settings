#pragma once

#include <lerp/kit/UI.hpp>

#include <QFont>
#include <QPointer>
#include <QQuickWindow>
#include <QRectF>
#include <QString>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace lerp::settings::ui {

using namespace lerp::kit;

// Physical-pixel snapping helpers for custom QQuickPaintedItem canvases (HiDPI / 1.5x safe).
[[nodiscard]] inline qreal itemDpr(const QQuickItem* item) noexcept {
  if (item && item->window()) {
    const qreal dpr = item->window()->devicePixelRatio();
    if (dpr > 0.0) return dpr;
  }
  return 1.0;
}

[[nodiscard]] inline qreal snapPhys(qreal v, qreal dpr) noexcept {
  return std::round(v * dpr) / dpr;
}

[[nodiscard]] inline QRectF snapPhysRect(const QRectF& r, qreal dpr) noexcept {
  const qreal x1 = snapPhys(r.left(), dpr);
  const qreal y1 = snapPhys(r.top(), dpr);
  const qreal x2 = snapPhys(r.right(), dpr);
  const qreal y2 = snapPhys(r.bottom(), dpr);
  return QRectF(x1, y1, std::max<qreal>(0.0, x2 - x1), std::max<qreal>(0.0, y2 - y1));
}

// Native LerpKit PreferencesGroup builder with optional header suffix control & description.
inline PreferencesGroup* makeGroup(FlexItem* parent, const QString& title = {},
                                   QQuickItem* headerSuffix = nullptr,
                                   const QString& description = {}) {
  auto* group = lerp::kit::ui::PreferencesGroup(title)
                    .also([&](PreferencesGroup* g) {
                      if (!description.isEmpty()) g->setDescription(description);
                      if (headerSuffix) g->setHeaderSuffix(headerSuffix);
                    })
                    .get();
  parent->addChild(group, 0.0);
  return group;
}

// Native elevated Card (Radius::Card = 14dp) wrapping a custom body widget.
inline Card* makeContentCard(FlexItem* parent, QQuickItem* body, const QString& title = {}) {
  auto* card = lerp::kit::ui::Card(title)
                   .also([body](Card* c) {
                     if (body) c->setBody(body);
                   })
                   .get();
  parent->addChild(card, 0.0);
  return card;
}

// Rounded icon box used on Hero cards (System About, etc.).
inline FlexItem* makeHeroIconBox(IconId icon, qreal boxSize = Tokens::ControlSize::HeroBtn,
                                 qreal iconPx = 18.0) {
  return lerp::kit::ui::HStack()
      .bg(ColorRole::SurfaceHigh, Tokens::Radius::Lg)
      .fixedSize(boxSize, boxSize)
      .align(FlexAlign::Center)
      .justify(FlexJustify::Center)
      .children(
          lerp::kit::ui::Icon(icon)
              .iconSize(iconPx)
              .color(ColorRole::Text))
      .get();
}

// ActionRow helper attached to a PreferencesGroup.
inline ActionRow* addActionRow(PreferencesGroup* group, const QString& title,
                               const QString& subtitle = {}, QQuickItem* suffix = nullptr,
                               IconId icon = IconId::None) {
  auto* row = lerp::kit::ui::ActionRow(title)
                  .also([&](ActionRow* r) {
                    if (!subtitle.isEmpty()) r->setSubtitle(subtitle);
                    if (icon != IconId::None) r->setIcon(icon, ColorRole::TextMuted);
                    if (suffix) r->addSuffix(suffix);
                  })
                  .get();
  group->addRow(row);
  return row;
}

// Native SwitchRow attached to a PreferencesGroup.
inline SwitchRow* addSwitchRow(PreferencesGroup* group, const QString& title,
                               const QString& subtitle, bool initial,
                               std::function<void(bool)> onToggled,
                               IconId icon = IconId::None) {
  auto* row = lerp::kit::ui::SwitchRow(title)
                  .checked(initial)
                  .onToggled(std::move(onToggled))
                  .also([&](SwitchRow* r) {
                    if (!subtitle.isEmpty()) r->setSubtitle(subtitle);
                    if (icon != IconId::None) r->setIcon(icon, ColorRole::TextMuted);
                  })
                  .get();
  group->addRow(row);
  return row;
}

// Native ComboRow attached to a PreferencesGroup (uniform 176dp pill unless explicit width passed).
inline ComboRow* addComboRow(PreferencesGroup* group, const QString& title,
                             const QString& subtitle, const std::vector<QString>& options,
                             int initialIdx, std::function<void(int)> onChanged,
                             IconId icon = IconId::None, qreal comboWidth = 176.0) {
  auto* row = lerp::kit::ui::ComboRow(title)
                  .comboWidth(comboWidth)
                  .options(options)
                  .selectedIndex(initialIdx)
                  .onChanged(std::move(onChanged))
                  .also([&](ComboRow* r) {
                    if (!subtitle.isEmpty()) r->setSubtitle(subtitle);
                    if (icon != IconId::None) r->setIcon(icon, ColorRole::TextMuted);
                  })
                  .get();
  group->addRow(row);
  return row;
}

// Native SliderRow attached to a PreferencesGroup (for numeric readouts with short unit suffix).
inline SliderRow* addNativeSliderRow(PreferencesGroup* group, const QString& title,
                                     const QString& subtitle, double minVal, double maxVal,
                                     double step, double initial, const QString& unitSuffix,
                                     int decimals, std::function<void(double)> onChanged,
                                     IconId icon = IconId::None, bool enabled = true) {
  auto* row = lerp::kit::ui::SliderRow(title)
                  .range(minVal, maxVal)
                  .step(step)
                  .decimals(decimals)
                  .unitSuffix(unitSuffix)
                  .sliderWidth(182.0)
                  .value(initial)
                  .onValueChanged(std::move(onChanged))
                  .enabled(enabled)
                  .also([&](SliderRow* r) {
                    if (!subtitle.isEmpty()) r->setSubtitle(subtitle);
                    if (icon != IconId::None) r->setIcon(icon, ColorRole::TextMuted);
                    r->slider()->setEnabled(enabled);
                  })
                  .get();
  group->addRow(row);
  return row;
}

struct SliderHandle {
  Slider* slider = nullptr;
  Label* label = nullptr;
  ActionRow* row = nullptr;
  std::function<QString(double)> fmt;

  void setValue(double v) const {
    if (slider) slider->setValue(v);
    if (label) label->setText(fmt ? fmt(v) : QString::number(v));
  }

  void setEnabled(bool on) const {
    if (slider) slider->setEnabled(on);
    if (row) row->setEnabled(on);
  }
};

// ActionRow-backed slider for custom formatters ("Center" / "L 50%", "4000 K") or end labels.
inline SliderHandle addFormattedSliderRow(PreferencesGroup* group, const QString& title,
                                          const QString& subtitle, double minVal, double maxVal,
                                          double step, double initial,
                                          std::function<QString(double)> fmtFn,
                                          std::function<void(double)> onChanged,
                                          const QString& leftEnd = {}, const QString& rightEnd = {},
                                          bool enabled = true, IconId icon = IconId::None) {
  const bool hasEnds = !leftEnd.isEmpty() || !rightEnd.isEmpty();
  Slider* sl = nullptr;
  Label* valLbl = nullptr;

  auto* slCol = lerp::kit::ui::VStack()
                    .spacing(Tokens::Space::Xs)
                    .fixedWidth(182.0)
                    .children(
                        lerp::kit::ui::Slider()
                            .range(minVal, maxVal)
                            .step(step)
                            .value(initial)
                            .enabled(enabled)
                            .width(182.0)
                            .ref(sl),
                        lerp::kit::ui::When(hasEnds, [&]() {
                          return lerp::kit::ui::HStack().children(
                              lerp::kit::ui::Text(leftEnd)
                                  .fontSize(Tokens::Type::Caption)
                                  .color(ColorRole::TextSubtle)
                                  .grow(1.0),
                              lerp::kit::ui::Text(rightEnd)
                                  .fontSize(Tokens::Type::Caption)
                                  .color(ColorRole::TextSubtle)
                                  .align(TextAlign::End));
                        }))
                    .get();

  auto* right = lerp::kit::ui::HStack()
                    .align(hasEnds ? FlexAlign::Start : FlexAlign::Center)
                    .spacing(Tokens::Space::Md)
                    .children(
                        lerp::kit::ui::Child(slCol, 0.0),
                        lerp::kit::ui::Text(fmtFn ? fmtFn(initial) : QString::number(initial))
                            .font(Tokens::Type::BodySm, QFont::Medium)
                            .color(ColorRole::TextSecondary)
                            .align(TextAlign::End)
                            .also([](Label* l) { l->setFixedWidth(56.0); })
                            .ref(valLbl))
                    .get();

  sl->setOnValueChanged([valLbl, fmtFn, cb = std::move(onChanged)](double v) {
    valLbl->setText(fmtFn ? fmtFn(v) : QString::number(v));
    if (cb) cb(v);
  });

  auto* row = addActionRow(group, title, subtitle, right, icon);
  if (!enabled) row->setEnabled(false);
  return {sl, valLbl, row, std::move(fmtFn)};
}

// Read-only key/value ActionRow (sans-serif UI typography).
inline Label* addValueRow(PreferencesGroup* group, const QString& title, const QString& value,
                          const QString& subtitle = {}, IconId icon = IconId::None) {
  auto* v = lerp::kit::ui::Text(value.isEmpty() ? QStringLiteral("—") : value)
                .fontSize(Tokens::Type::BodySm)
                .color(ColorRole::TextSecondary)
                .align(TextAlign::End)
                .elide(TextElide::Left)
                .get();
  addActionRow(group, title, subtitle, v, icon);
  return v;
}

// Navigation drill-down ActionRow with native chevron & click handler.
inline ActionRow* addNavRow(PreferencesGroup* group, const QString& title, const QString& subtitle,
                            const QString& trailingText, IconId icon, std::function<void()> onClick) {
  auto* row = lerp::kit::ui::ActionRow(title)
                  .chevron(true)
                  .onActivated(std::move(onClick))
                  .also([&](ActionRow* r) {
                    if (!subtitle.isEmpty()) r->setSubtitle(subtitle);
                    if (icon != IconId::None) r->setIcon(icon, ColorRole::TextMuted);
                    if (!trailingText.isEmpty()) {
                      r->addSuffix(lerp::kit::ui::Text(trailingText)
                                       .fontSize(Tokens::Type::BodySm)
                                       .color(ColorRole::TextSecondary)
                                       .get());
                    }
                  })
                  .get();
  group->addRow(row);
  return row;
}

// Loading placeholder ActionRow with live Spinner.
inline ActionRow* addLoadingRow(PreferencesGroup* group, const QString& text) {
  auto* sp = lerp::kit::ui::Spinner(16.0).color(ColorRole::TextMuted).get();
  auto* row = lerp::kit::ui::ActionRow(text).prefix(sp).get();
  group->addRow(row);
  return row;
}

// Full-row destructive or suggested ButtonRow attached to a PreferencesGroup.
inline ButtonRow* addButtonRow(PreferencesGroup* group, const QString& title, RowTone tone,
                               std::function<void()> onActivated,
                               IconId startIcon = IconId::None) {
  auto* row = lerp::kit::ui::ButtonRow(title)
                  .tone(tone)
                  .onActivated(std::move(onActivated))
                  .also([startIcon](ButtonRow* r) {
                    if (startIcon != IconId::None) r->setStartIcon(startIcon);
                  })
                  .get();
  group->addRow(row);
  return row;
}

inline FlexItem* makeStatusPill(const QString& text, ColorRole bg = ColorRole::SurfaceHigh,
                                ColorRole fg = ColorRole::TextMuted) {
  auto badge = lerp::kit::makeBadge(text, bg, fg, Tokens::Radius::Pill);
  badge.root->setPadding(Tokens::Space::Xs, Tokens::Space::Md);
  badge.label->setFontSize(Tokens::Type::Label);
  return badge.root;
}

inline Button* makeActionButton(const QString& text, ButtonVariant variant, std::function<void()> cb,
                                qreal height = Tokens::ControlSize::Sm) {
  return lerp::kit::ui::Button(text)
      .font(Tokens::Type::BodySm, QFont::Medium)
      .variant(variant == ButtonVariant::Subtle ? ButtonVariant::Secondary : variant)
      .radius(Tokens::Radius::Md)
      .controlHeight(height)
      .onClick(std::move(cb))
      .get();
}

// Compact StatusPage empty state embedded cleanly inside a PreferencesGroup.
inline StatusPage* addEmptyStatusRow(PreferencesGroup* group, IconId icon, const QString& title,
                                     const QString& description = {}) {
  auto* sp = lerp::kit::ui::StatusPage(title)
                 .compact(true)
                 .icon(icon, ColorRole::TextMuted)
                 .also([&](StatusPage* s) {
                   if (!description.isEmpty()) s->setDescription(description);
                 })
                 .get();
  group->addRow(sp);
  return sp;
}

// Native Card wrapping a compact StatusPage for empty / disabled states.
inline Card* makeStatusCard(FlexItem* parent, IconId icon, const QString& title,
                            const QString& description, const QString& ctaLabel = {},
                            std::function<void()> onCta = {}) {
  auto* sp = lerp::kit::ui::StatusPage(title)
                 .compact(true)
                 .icon(icon, ColorRole::TextMuted)
                 .also([&](StatusPage* s) {
                   if (!description.isEmpty()) s->setDescription(description);
                   if (!ctaLabel.isEmpty() && onCta) s->setPrimaryAction(ctaLabel, std::move(onCta));
                 })
                 .get();
  return makeContentCard(parent, sp);
}

inline void relayoutAncestors(QQuickItem* item) {
  if (!item) return;
  if (auto* fl = qobject_cast<FlexItem*>(item)) fl->markLayoutDirty();
  for (QQuickItem* p = item->parentItem(); p != nullptr; p = p->parentItem()) {
    if (auto* fl = qobject_cast<FlexItem*>(p)) fl->markLayoutDirty();
  }
  if (auto* win = qobject_cast<Window*>(item->window())) {
    win->relayoutIfDirty(false);
  }
}

// Deduplicated Spinner + Action Button cluster with proper parent FlexItem relayout on toggle.
struct SpinnerActionHandle {
  QPointer<FlexItem> container;
  QPointer<Spinner> spinner;
  QPointer<Button> button;

  void setBusy(bool busy, const QString& busyText, const QString& idleText,
               bool disableWhileBusy = true) const {
    if (button) {
      button->setText(busy ? busyText : idleText);
      if (disableWhileBusy) button->setEnabled(!busy);
    }
    if (spinner) {
      spinner->setVisible(busy);
      spinner->setSpinning(busy);
    }
    relayoutAncestors(container);
  }
};

inline SpinnerActionHandle makeSpinnerAction(const QString& label,
                                             std::function<void()> onClick = {},
                                             ButtonVariant variant = ButtonVariant::Utility) {
  Spinner* sp = nullptr;
  auto* btn = makeActionButton(label, variant, std::move(onClick), Tokens::ControlSize::Sm);
  auto* wrap = lerp::kit::ui::HStack()
                   .align(FlexAlign::Center)
                   .spacing(Tokens::Space::Sm)
                   .children(
                       lerp::kit::ui::Spinner(14.0)
                           .spinning(false)
                           .visible(false)
                           .ref(sp),
                       lerp::kit::ui::Child(btn, 0.0))
                   .get();
  return {wrap, sp, btn};
}

} // namespace lerp::settings::ui
