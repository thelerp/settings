#pragma once

#include "lerp/kit/LerpKit.hpp"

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
  auto* group = new PreferencesGroup();
  if (!title.isEmpty()) group->setTitle(title);
  if (!description.isEmpty()) group->setDescription(description);
  if (headerSuffix) group->setHeaderSuffix(headerSuffix);
  parent->addChild(group, 0.0);
  return group;
}

// Native elevated Card (Radius::Card = 14dp) wrapping a custom body widget.
inline Card* makeContentCard(FlexItem* parent, QQuickItem* body, const QString& title = {}) {
  auto* card = new Card();
  if (!title.isEmpty()) card->setTitle(title);
  if (body) card->setBody(body);
  parent->addChild(card, 0.0);
  return card;
}

// Rounded icon box used on Hero cards (System About, etc.).
inline FlexItem* makeHeroIconBox(IconId icon, qreal boxSize = Tokens::ControlSize::HeroBtn,
                                 qreal iconPx = 18.0) {
  auto* box = new FlexItem(FlexDirection::Row);
  box->setBackground(ColorRole::SurfaceHigh, Tokens::Radius::Lg);
  box->setFixedWidth(boxSize);
  box->setFixedHeight(boxSize);
  box->setAlign(FlexAlign::Center);
  box->setJustify(FlexJustify::Center);
  auto* ic = new Icon();
  ic->setIcon(icon);
  ic->setSize(iconPx);
  ic->setColorRole(ColorRole::Text);
  box->addChild(ic, 0.0);
  return box;
}

// ActionRow helper attached to a PreferencesGroup.
inline ActionRow* addActionRow(PreferencesGroup* group, const QString& title,
                               const QString& subtitle = {}, QQuickItem* suffix = nullptr,
                               IconId icon = IconId::None) {
  auto* row = new ActionRow();
  row->setTitle(title);
  if (!subtitle.isEmpty()) row->setSubtitle(subtitle);
  if (icon != IconId::None) row->setIcon(icon, ColorRole::TextMuted);
  if (suffix) row->addSuffix(suffix);
  group->addRow(row);
  return row;
}

// Native SwitchRow attached to a PreferencesGroup.
inline SwitchRow* addSwitchRow(PreferencesGroup* group, const QString& title,
                               const QString& subtitle, bool initial,
                               std::function<void(bool)> onToggled,
                               IconId icon = IconId::None) {
  auto* row = new SwitchRow();
  row->setTitle(title);
  if (!subtitle.isEmpty()) row->setSubtitle(subtitle);
  if (icon != IconId::None) row->setIcon(icon, ColorRole::TextMuted);
  row->setChecked(initial);
  row->setOnToggled(std::move(onToggled));
  group->addRow(row);
  return row;
}

// Native ComboRow attached to a PreferencesGroup (uniform 176dp pill unless explicit width passed).
inline ComboRow* addComboRow(PreferencesGroup* group, const QString& title,
                             const QString& subtitle, const std::vector<QString>& options,
                             int initialIdx, std::function<void(int)> onChanged,
                             IconId icon = IconId::None, qreal comboWidth = 176.0) {
  auto* row = new ComboRow();
  row->setTitle(title);
  if (!subtitle.isEmpty()) row->setSubtitle(subtitle);
  if (icon != IconId::None) row->setIcon(icon, ColorRole::TextMuted);
  row->setComboWidth(comboWidth);
  row->setOptions(options);
  row->setSelectedIndex(initialIdx);
  row->setOnChanged(std::move(onChanged));
  group->addRow(row);
  return row;
}

// Native SliderRow attached to a PreferencesGroup (for numeric readouts with short unit suffix).
inline SliderRow* addNativeSliderRow(PreferencesGroup* group, const QString& title,
                                     const QString& subtitle, double minVal, double maxVal,
                                     double step, double initial, const QString& unitSuffix,
                                     int decimals, std::function<void(double)> onChanged,
                                     IconId icon = IconId::None, bool enabled = true) {
  auto* row = new SliderRow();
  row->setTitle(title);
  if (!subtitle.isEmpty()) row->setSubtitle(subtitle);
  if (icon != IconId::None) row->setIcon(icon, ColorRole::TextMuted);
  row->setRange(minVal, maxVal);
  row->setStep(step);
  row->setDecimals(decimals);
  row->setUnitSuffix(unitSuffix);
  row->setSliderWidth(182.0);
  row->setValue(initial);
  row->setOnValueChanged(std::move(onChanged));
  row->setEnabled(enabled);
  row->slider()->setEnabled(enabled);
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
  auto* right = new FlexItem(FlexDirection::Row);
  right->setAlign(leftEnd.isEmpty() && rightEnd.isEmpty() ? FlexAlign::Center : FlexAlign::Start);
  right->setSpacing(Tokens::Space::Md);

  auto* slCol = new FlexItem(FlexDirection::Column);
  slCol->setSpacing(Tokens::Space::Xs);
  slCol->setFixedWidth(182.0);

  auto* sl = new Slider();
  sl->setRange(minVal, maxVal);
  sl->setStep(step);
  sl->setValue(initial);
  sl->setEnabled(enabled);
  sl->setImplicitWidth(182.0);
  sl->setWidth(182.0);
  slCol->addChild(sl, 0.0);

  if (!leftEnd.isEmpty() || !rightEnd.isEmpty()) {
    auto* endRow = new FlexItem(FlexDirection::Row);
    auto* ll = new Label();
    ll->setText(leftEnd);
    ll->setFontSize(Tokens::Type::Caption);
    ll->setColorRole(ColorRole::TextSubtle);
    endRow->addChild(ll, 1.0);
    auto* rl = new Label();
    rl->setText(rightEnd);
    rl->setFontSize(Tokens::Type::Caption);
    rl->setColorRole(ColorRole::TextSubtle);
    rl->setTextAlign(TextAlign::End);
    endRow->addChild(rl, 0.0);
    slCol->addChild(endRow, 0.0);
  }
  right->addChild(slCol, 0.0);

  auto* valLbl = new Label();
  valLbl->setText(fmtFn ? fmtFn(initial) : QString::number(initial));
  valLbl->setFontSize(Tokens::Type::BodySm);
  valLbl->setFontWeight(QFont::Medium);
  valLbl->setColorRole(ColorRole::TextSecondary);
  valLbl->setTextAlign(TextAlign::End);
  valLbl->setFixedWidth(56.0);
  right->addChild(valLbl, 0.0);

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
  auto* v = new Label();
  v->setText(value.isEmpty() ? QStringLiteral("—") : value);
  v->setFontSize(Tokens::Type::BodySm);
  v->setColorRole(ColorRole::TextSecondary);
  v->setTextAlign(TextAlign::End);
  v->setElide(TextElide::Left);
  addActionRow(group, title, subtitle, v, icon);
  return v;
}

// Navigation drill-down ActionRow with native chevron & click handler.
inline ActionRow* addNavRow(PreferencesGroup* group, const QString& title, const QString& subtitle,
                            const QString& trailingText, IconId icon, std::function<void()> onClick) {
  auto* row = new ActionRow();
  row->setTitle(title);
  if (!subtitle.isEmpty()) row->setSubtitle(subtitle);
  if (icon != IconId::None) row->setIcon(icon, ColorRole::TextMuted);
  if (!trailingText.isEmpty()) {
    auto* tl = new Label();
    tl->setText(trailingText);
    tl->setFontSize(Tokens::Type::BodySm);
    tl->setColorRole(ColorRole::TextSecondary);
    row->addSuffix(tl);
  }
  row->setShowChevron(true);
  row->setOnActivated(std::move(onClick));
  group->addRow(row);
  return row;
}

// Loading placeholder ActionRow with live Spinner.
inline ActionRow* addLoadingRow(PreferencesGroup* group, const QString& text) {
  auto* sp = new Spinner();
  sp->setSize(16.0);
  sp->setColorRole(ColorRole::TextMuted);
  auto* row = new ActionRow();
  row->setTitle(text);
  row->addPrefix(sp);
  group->addRow(row);
  return row;
}

// Full-row destructive or suggested ButtonRow attached to a PreferencesGroup.
inline ButtonRow* addButtonRow(PreferencesGroup* group, const QString& title, RowTone tone,
                               std::function<void()> onActivated,
                               IconId startIcon = IconId::None) {
  auto* row = new ButtonRow();
  row->setTitle(title);
  row->setTone(tone);
  if (startIcon != IconId::None) row->setStartIcon(startIcon);
  row->setOnActivated(std::move(onActivated));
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
  auto* b = new Button();
  b->setText(text);
  b->setFontSize(Tokens::Type::BodySm);
  b->setFontWeight(QFont::Medium);
  b->setVariant(variant == ButtonVariant::Subtle ? ButtonVariant::Secondary : variant);
  b->setRadius(Tokens::Radius::Md);
  b->setControlHeight(height);
  b->setOnClick(std::move(cb));
  return b;
}

// Compact StatusPage empty state embedded cleanly inside a PreferencesGroup.
inline StatusPage* addEmptyStatusRow(PreferencesGroup* group, IconId icon, const QString& title,
                                     const QString& description = {}) {
  auto* sp = new StatusPage();
  sp->setCompact(true);
  sp->setIcon(icon, ColorRole::TextMuted);
  sp->setTitle(title);
  if (!description.isEmpty()) sp->setDescription(description);
  group->addRow(sp);
  return sp;
}

// Native Card wrapping a compact StatusPage for empty / disabled states.
inline Card* makeStatusCard(FlexItem* parent, IconId icon, const QString& title,
                            const QString& description, const QString& ctaLabel = {},
                            std::function<void()> onCta = {}) {
  auto* sp = new StatusPage();
  sp->setCompact(true);
  sp->setIcon(icon, ColorRole::TextMuted);
  sp->setTitle(title);
  if (!description.isEmpty()) sp->setDescription(description);
  if (!ctaLabel.isEmpty() && onCta) sp->setPrimaryAction(ctaLabel, std::move(onCta));
  return makeContentCard(parent, sp);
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
    if (container) {
      container->markLayoutDirty();
      for (QQuickItem* p = container->parentItem(); p != nullptr; p = p->parentItem()) {
        if (auto* fl = qobject_cast<FlexItem*>(p)) fl->markLayoutDirty();
      }
      if (auto* win = qobject_cast<Window*>(container->window())) {
        win->relayoutIfDirty(false);
      }
    }
  }
};

inline SpinnerActionHandle makeSpinnerAction(const QString& label,
                                             std::function<void()> onClick = {},
                                             ButtonVariant variant = ButtonVariant::Utility) {
  auto* wrap = new FlexItem(FlexDirection::Row);
  wrap->setAlign(FlexAlign::Center);
  wrap->setSpacing(Tokens::Space::Sm);

  auto* sp = new Spinner();
  sp->setSize(14.0);
  sp->setSpinning(false);
  sp->setVisible(false);
  wrap->addChild(sp, 0.0);

  auto* btn = makeActionButton(label, variant, std::move(onClick), Tokens::ControlSize::Sm);
  wrap->addChild(btn, 0.0);
  return {wrap, sp, btn};
}

} // namespace lerp::settings::ui
