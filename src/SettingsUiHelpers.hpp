#pragma once

#include <lerp/kit/UI.hpp>

#include <QFont>
#include <QPointer>
#include <QQuickWindow>
#include <QRectF>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace lerp::settings::ui {

using namespace lerp::kit;

inline constexpr qreal kComboDefaultWidth = 176.0;
inline constexpr qreal kNativeSliderWidth = 182.0;
inline constexpr qreal kFormattedSliderWidth = 182.0;
inline constexpr qreal kSliderValueLabelWidth = 56.0;
inline constexpr qreal kModalMinHeight = Tokens::ControlSize::HeaderTall * 2.5;
inline constexpr qreal kPickerDefaultWidth = 440.0;
inline constexpr qreal kPickerDefaultListHeight = 320.0;

// Physical-pixel snapping for custom QQuickPaintedItem canvases (HiDPI / 1.5x safe).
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

[[nodiscard]] inline QString stripDesktopSuffix(const QString& id) {
  const QString trimmed = id.trimmed();
  if (trimmed.endsWith(QLatin1String(".desktop"), Qt::CaseInsensitive)) {
    return trimmed.chopped(8);
  }
  return trimmed;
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

inline Card* makeContentCard(FlexItem* parent, QQuickItem* body, const QString& title = {}) {
  auto* card = lerp::kit::ui::Card(title)
                   .also([body](Card* c) {
                     if (body) c->setBody(body);
                   })
                   .get();
  parent->addChild(card, 0.0);
  return card;
}

// Rounded icon tile used on hero cards (About, App Details, etc.).
inline FlexItem* makeHeroIconBox(IconId icon, qreal boxSize = Tokens::ControlSize::HeroBtn,
                                 qreal iconPx = Tokens::Type::TitleLg) {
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

inline ComboRow* addComboRow(PreferencesGroup* group, const QString& title,
                             const QString& subtitle, const std::vector<QString>& options,
                             int initialIdx, std::function<void(int)> onChanged,
                             IconId icon = IconId::None, qreal comboWidth = kComboDefaultWidth) {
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

// Numeric slider row with unit suffix.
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
                  .sliderWidth(kNativeSliderWidth)
                  .value(initial)
                  .onValueChanged(std::move(onChanged))
                  .enabled(enabled)
                  .also([&](SliderRow* r) {
                    if (!subtitle.isEmpty()) r->setSubtitle(subtitle);
                    if (icon != IconId::None) r->setIcon(icon, ColorRole::TextMuted);
                  })
                  .get();
  group->addRow(row);
  return row;
}

struct SliderHandle {
  QPointer<Slider> slider;
  QPointer<Label> valueLabel;
  QPointer<ActionRow> row;
  std::function<QString(double)> fmt;

  void setValue(double v) const {
    if (slider) slider->setValue(v);
    if (valueLabel) valueLabel->setText(fmt ? fmt(v) : QString::number(v));
  }

  void setEnabled(bool on) const {
    if (row) {
      row->setEnabled(on);
    } else if (slider) {
      slider->setEnabled(on);
    }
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
                    .fixedWidth(kFormattedSliderWidth)
                    .children(
                        lerp::kit::ui::Slider()
                            .range(minVal, maxVal)
                            .step(step)
                            .value(initial)
                            .width(kFormattedSliderWidth)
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
                            .also([](Label* l) { l->setFixedWidth(kSliderValueLabelWidth); })
                            .ref(valLbl))
                    .get();

  QPointer<Label> safeValLbl(valLbl);
  sl->setOnValueChanged([safeValLbl, fmtFn, cb = std::move(onChanged)](double v) {
    if (safeValLbl) safeValLbl->setText(fmtFn ? fmtFn(v) : QString::number(v));
    if (cb) cb(v);
  });

  auto* row = addActionRow(group, title, subtitle, right, icon);
  if (!enabled) row->setEnabled(false);
  return {sl, valLbl, row, std::move(fmtFn)};
}

// Read-only key/value row.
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

// Drill-down navigation row with trailing chevron.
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

// Loading placeholder row with spinner.
inline ActionRow* addLoadingRow(PreferencesGroup* group, const QString& text) {
  auto* sp = lerp::kit::ui::Spinner(Tokens::Type::Title).color(ColorRole::TextMuted).get();
  auto* row = lerp::kit::ui::ActionRow(text).prefix(sp).get();
  group->addRow(row);
  return row;
}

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

struct SemanticPillHandle {
  QPointer<FlexItem> pill;
  QPointer<Label> label;
};

inline SemanticPillHandle makeSemanticPill(const QString& text, ColorRole bg, ColorRole fg) {
  auto badge = lerp::kit::makeBadge(text, bg, fg, Tokens::Radius::Pill);
  badge.root->setPadding(Tokens::Space::Xs, Tokens::Space::Md);
  badge.label->setFontSize(Tokens::Type::Label);
  return {badge.root, badge.label};
}

inline void updateSemanticPill(const SemanticPillHandle& h, const QString& text,
                               ColorRole bg, ColorRole fg) {
  if (h.pill) h.pill->setBackgroundRole(bg);
  if (h.label) {
    h.label->setText(text);
    h.label->setColorRole(fg);
  }
  if (h.pill) relayoutAncestors(h.pill);
}

inline FlexItem* makeStatusPill(const QString& text, ColorRole bg = ColorRole::SurfaceHigh,
                                ColorRole fg = ColorRole::TextMuted) {
  return makeSemanticPill(text, bg, fg).pill;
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

// Compact empty-state row inside a PreferencesGroup.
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

// Card wrapping a compact StatusPage for empty or disabled states.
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

// Inline spinner + action button pair that relayouts its ancestors on busy toggle.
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
                       lerp::kit::ui::Spinner(Tokens::Type::Body)
                           .spinning(false)
                           .visible(false)
                           .ref(sp),
                       lerp::kit::ui::Child(btn, 0.0))
                   .get();
  return {wrap, sp, btn};
}

// Compact Up / Down / optional Remove action suffix for reorderable rows.
inline FlexItem* makeReorderSuffix(int index, int count,
                                   std::function<void(int delta)> onMove,
                                   std::function<void()> onRemove,
                                   bool canRemove = true) {
  const bool hasMove = static_cast<bool>(onMove);
  auto* upBtn = makeIconButton(
      IconId::ArrowUp,
      [onMove]() {
        if (onMove) onMove(-1);
      },
      Tokens::ControlSize::Sm, Tokens::Type::Body, ButtonVariant::Ghost);
  upBtn->setEnabled(hasMove && index > 0);

  auto* downBtn = makeIconButton(
      IconId::ArrowDown,
      [move = std::move(onMove)]() {
        if (move) move(1);
      },
      Tokens::ControlSize::Sm, Tokens::Type::Body, ButtonVariant::Ghost);
  downBtn->setEnabled(hasMove && index >= 0 && index + 1 < count);

  auto* row = lerp::kit::ui::HStack()
                  .align(FlexAlign::Center)
                  .spacing(Tokens::Space::Xs)
                  .children(lerp::kit::ui::Child(upBtn, 0.0),
                            lerp::kit::ui::Child(downBtn, 0.0))
                  .get();
  if (canRemove) {
    const bool hasRemove = static_cast<bool>(onRemove);
    auto* remBtn = makeIconButton(IconId::Trash, std::move(onRemove),
                                  Tokens::ControlSize::Sm, Tokens::Type::Body,
                                  ButtonVariant::Ghost);
    remBtn->setEnabled(hasRemove);
    row->addChild(remBtn, 0.0);
  }
  return row;
}

// Re-measures a modal card after dynamic content changes, clamping to the window viewport.
inline void syncModalCardHeight(FlexItem* card, qreal width, qreal minHeight = kModalMinHeight) {
  if (!card) return;
  if (width > 0.0) card->setFixedWidth(width);
  card->setFixedHeight(0.0);
  card->relayout(true);

  qreal h = std::max<qreal>(minHeight, card->implicitHeight());
  QQuickWindow* win = card->window();
  if (win && win->height() > 0) {
    const qreal maxH = std::max<qreal>(minHeight, win->height() - Tokens::Space::Xl * 2.0);
    h = std::min(h, maxH);
  }
  const qreal w = width > 0.0 ? width : (card->width() > 0.0 ? card->width() : card->implicitWidth());
  card->setFixedHeight(h);
  if (!qFuzzyCompare(card->width(), w) || !qFuzzyCompare(card->height(), h)) {
    card->setSize(QSizeF(w, h));
  }
  card->relayout(true);

  if (win && win->height() > 0) {
    const qreal maxY = std::max<qreal>(Tokens::Space::Sm, win->height() - h - Tokens::Space::Sm);
    card->setY(std::round(std::clamp<qreal>(card->y(), Tokens::Space::Sm, maxY)));
  }
}

// Sizes, centers, and shows a modal card inside Window's OverlayLayer.
inline void presentModalCard(Window* win, FlexItem* card, qreal width,
                             qreal minHeight = kModalMinHeight,
                             std::function<void()> onDismiss = {}) {
  if (!win || !card) return;
  if (width > 0.0) card->setFixedWidth(width);
  card->relayout(true);

  const qreal w = width > 0.0 ? width : (card->width() > 0.0 ? card->width() : card->implicitWidth());
  const qreal maxH = std::max<qreal>(minHeight, win->height() - Tokens::Space::Xl * 2.0);
  const qreal cardH = std::clamp<qreal>(card->implicitHeight(), minHeight, maxH);
  card->setFixedHeight(cardH);
  card->setSize(QSizeF(w, cardH));
  card->relayout(true);

  const QPointF pos(std::max<qreal>(Tokens::Space::Lg, (win->width() - w) * 0.5),
                    std::max<qreal>(Tokens::Space::Xl, (win->height() - cardH) * 0.44));
  win->showOverlay(card, pos, true, std::move(onDismiss));
}

inline void showDestructiveConfirmDialog(Window* win, IconId icon, const QString& heading,
                                         const QString& body, const QString& confirmLabel,
                                         std::function<void()> onConfirm) {
  if (!win) return;
  showAlertDialog(win, {
      .icon = icon,
      .heading = heading,
      .body = body,
      .responses = {
          {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
          {QStringLiteral("confirm"), confirmLabel, RowTone::Destructive, true},
      },
      .onResponse = [cb = std::move(onConfirm)](const QString& id) {
        if (id == QLatin1String("confirm") && cb) cb();
      },
  });
}

struct SearchablePickerItem {
  QString id;
  QString title;
  QString subtitle;
  QString searchText;
  bool active = false;
};

struct SearchablePickerSpec {
  QString title;
  QString placeholder;
  QString emptyText;
  QString activeTag;
  qreal width = kPickerDefaultWidth;
  qreal listHeight = kPickerDefaultListHeight;
  QVector<SearchablePickerItem> items;
  std::function<void(const SearchablePickerItem&)> onPick;
};

inline void showSearchablePickerModal(Window* win, SearchablePickerSpec spec) {
  if (!win) return;

  struct PickerRow final : VirtualRow {
    FlexItem* root = nullptr;
    Label* titleLbl = nullptr;
    Label* subLbl = nullptr;
    Label* tagLbl = nullptr;
    Icon* checkIc = nullptr;
    QPointer<Window> win;
    QString activeTag;
    std::shared_ptr<QVector<SearchablePickerItem>> items;
    std::function<void(const SearchablePickerItem&)> onPick;

    QQuickItem* rootItem() const noexcept override { return root; }

    void bind(int index) override {
      boundIndex = index;
      if (!items || index < 0 || index >= items->size()) return;
      const auto& item = (*items)[index];
      if (titleLbl) {
        titleLbl->setText(item.title);
        titleLbl->setColorRole(item.active ? ColorRole::TextMuted : ColorRole::Text);
      }
      if (subLbl) {
        subLbl->setText(item.subtitle);
        subLbl->setVisibleInLayout(!item.subtitle.isEmpty());
      }
      if (tagLbl) {
        tagLbl->setText(activeTag);
        tagLbl->setVisibleInLayout(item.active && !activeTag.isEmpty());
      }
      if (checkIc) {
        checkIc->setVisibleInLayout(item.active);
      }
    }
  };

  QPointer<Window> safeWin(win);
  auto allItems = std::make_shared<QVector<SearchablePickerItem>>(std::move(spec.items));
  auto filtered = std::make_shared<QVector<SearchablePickerItem>>(*allItems);
  auto onPick = std::move(spec.onPick);
  const QString activeTag = spec.activeTag;
  const QString placeholder = spec.placeholder.isEmpty() ? QStringLiteral("Search…") : spec.placeholder;
  const QString emptyText = spec.emptyText.isEmpty() ? QStringLiteral("No matching items") : spec.emptyText;

  auto* list = new VirtualList();
  list->setRowHeight(Tokens::ControlSize::RowSpacious);
  list->setSpacing(Tokens::Space::Xxs);
  list->setRowFactory([safeWin, filtered, activeTag, onPick](QQuickItem* parent) -> std::unique_ptr<VirtualRow> {
    auto r = std::make_unique<PickerRow>();
    r->win = safeWin;
    r->activeTag = activeTag;
    r->items = filtered;
    r->onPick = onPick;
    r->root = lerp::kit::ui::HStack(parent)
                  .padding(Tokens::Space::Sm, Tokens::Space::Md)
                  .spacing(Tokens::Space::Md)
                  .align(FlexAlign::Center)
                  .radius(Tokens::Radius::Md)
                  .hover(ColorRole::SurfaceHigh)
                  .children(
                      lerp::kit::ui::VStack()
                          .spacing(Tokens::Space::Xxs)
                          .grow(1.0)
                          .children(
                              lerp::kit::ui::Text()
                                  .font(Tokens::Type::BodySm, QFont::Medium)
                                  .color(ColorRole::Text)
                                  .elide(TextElide::Right)
                                  .ref(r->titleLbl),
                              lerp::kit::ui::Text()
                                  .fontSize(Tokens::Type::Caption)
                                  .color(ColorRole::TextMuted)
                                  .elide(TextElide::Right)
                                  .ref(r->subLbl)),
                      lerp::kit::ui::Text(activeTag)
                          .fontSize(Tokens::Type::Caption)
                          .color(ColorRole::TextMuted)
                          .visible(false)
                          .ref(r->tagLbl),
                      lerp::kit::ui::Icon(IconId::Check)
                          .iconSize(Tokens::Type::Body)
                          .color(ColorRole::TextMuted)
                          .visible(false)
                          .ref(r->checkIc))
                  .get();

    PickerRow* raw = r.get();
    r->root->setOnClick([raw]() {
      if (!raw->items || raw->boundIndex < 0 || raw->boundIndex >= raw->items->size()) return;
      const SearchablePickerItem picked = (*raw->items)[raw->boundIndex];
      auto cb = raw->onPick;
      QPointer<Window> targetWin = raw->win;
      if (targetWin) targetWin->hideOverlay();
      if (cb) cb(picked);
    });
    return r;
  });

  QPointer<SearchField> safeSearch;
  QPointer<VirtualList> safeList(list);
  QPointer<FlexItem> safeEmpty;

  auto applyFilter = [safeList, safeEmpty, filtered, allItems](const QString& query) {
    const QString needle = query.trimmed();
    filtered->clear();
    filtered->reserve(allItems->size());
    for (const auto& item : *allItems) {
      if (needle.isEmpty() ||
          item.title.contains(needle, Qt::CaseInsensitive) ||
          item.subtitle.contains(needle, Qt::CaseInsensitive) ||
          item.searchText.contains(needle, Qt::CaseInsensitive) ||
          item.id.contains(needle, Qt::CaseInsensitive)) {
        filtered->push_back(item);
      }
    }
    const bool empty = filtered->isEmpty();
    if (safeList) {
      safeList->setCount(static_cast<int>(filtered->size()));
      safeList->setVisible(!empty);
    }
    if (safeEmpty) safeEmpty->setVisibleInLayout(empty);
  };

  auto* card =
      lerp::kit::ui::VStack()
          .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
          .padding(Tokens::Space::Xl, Tokens::Space::Xl)
          .spacing(Tokens::Space::Md)
          .fixedWidth(spec.width)
          .children(
              lerp::kit::ui::HStack()
                  .align(FlexAlign::Center)
                  .spacing(Tokens::Space::Sm)
                  .children(
                      lerp::kit::ui::Text(spec.title)
                          .font(Tokens::Type::Title, QFont::DemiBold)
                          .color(ColorRole::Text)
                          .elide(TextElide::Right)
                          .grow(1.0),
                      lerp::kit::ui::Child(
                          makeWindowControlButton(IconId::X, [safeWin]() {
                            if (safeWin) safeWin->hideOverlay();
                          }),
                          0.0)),
              lerp::kit::ui::SearchField(placeholder)
                  .showNavigation(false)
                  .ref(safeSearch),
              lerp::kit::ui::ZStack()
                  .fixedHeight(spec.listHeight)
                  .children(
                      lerp::kit::ui::Child(list, 0.0, ZAlign::Fill),
                      lerp::kit::ui::Box()
                          .padding(Tokens::Space::Md)
                          .zAlign(ZAlign::Center)
                          .visible(false)
                          .ref(safeEmpty)
                          .children(
                              lerp::kit::ui::Text(emptyText)
                                  .fontSize(Tokens::Type::BodySm)
                                  .color(ColorRole::TextMuted)
                                  .align(TextAlign::Center)
                                  .wrap(true))),
              lerp::kit::ui::HStack()
                  .justify(FlexJustify::End)
                  .children(
                      lerp::kit::ui::Child(
                          makeActionButton(QStringLiteral("Cancel"), ButtonVariant::Utility,
                                           [safeWin]() {
                                             if (safeWin) safeWin->hideOverlay();
                                           },
                                           Tokens::ControlSize::Md),
                          0.0)))
          .get();

  if (safeSearch) {
    safeSearch->setOnTextChanged(applyFilter);
  }
  applyFilter({});
  presentModalCard(win, card, spec.width);
  if (safeSearch) safeSearch->focusInput();
}

} // namespace lerp::settings::ui
