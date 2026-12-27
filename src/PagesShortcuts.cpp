#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include <lerp/core/ShortcutsBridge.h>
#include <lerp/kit/UI.hpp>

#include <QKeySequence>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <algorithm>
#include <memory>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

struct ShortcutEntry {
  QString id;
  QString category;
  QString title;
  QString defaultChord;
  QString chord;
  QString command;
  bool enabled = true;
  bool modified = false;
  bool custom = false;
};

std::vector<ShortcutEntry> parseShortcuts(const QVariantList& list) {
  std::vector<ShortcutEntry> out;
  out.reserve(static_cast<std::size_t>(list.size()));
  for (const QVariant& v : list) {
    const QVariantMap m = v.toMap();
    ShortcutEntry e;
    e.id = m.value(QStringLiteral("id")).toString();
    e.category = m.value(QStringLiteral("category")).toString();
    e.title = m.value(QStringLiteral("title")).toString();
    e.defaultChord = m.value(QStringLiteral("defaultChord")).toString();
    e.chord = m.value(QStringLiteral("chord")).toString().trimmed();
    e.command = m.value(QStringLiteral("command")).toString().trimmed();
    e.enabled = m.value(QStringLiteral("enabled"), true).toBool();
    e.modified = m.value(QStringLiteral("modified"), false).toBool();
    e.custom = m.value(QStringLiteral("custom"), false).toBool();
    if (!e.id.isEmpty()) out.push_back(std::move(e));
  }
  return out;
}

bool isModifierToken(const QString& upper) {
  return upper == QLatin1String("SUPER") || upper == QLatin1String("META") ||
         upper == QLatin1String("CTRL") || upper == QLatin1String("CONTROL") ||
         upper == QLatin1String("ALT") || upper == QLatin1String("SHIFT");
}

QString canonicalModifier(const QString& upper) {
  if (upper == QLatin1String("META")) return QStringLiteral("SUPER");
  if (upper == QLatin1String("CONTROL")) return QStringLiteral("CTRL");
  return upper;
}

bool containsControlChars(const QString& s) {
  for (const QChar c : s) {
    const ushort u = c.unicode();
    if (u < 0x20 || u == 0x7f) return true;
  }
  return false;
}

QString validateAndNormalizeChord(const QString& raw, QString& normalizedOut) {
  normalizedOut.clear();
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) {
    return QStringLiteral("Enter or press a key combination.");
  }
  if (containsControlChars(trimmed)) {
    return QStringLiteral("Shortcut contains unsupported control characters.");
  }

  const QStringList parts = trimmed.split(QLatin1Char('+'), Qt::KeepEmptyParts);
  QStringList mods;
  QString keyToken;

  for (const QString& rawPart : parts) {
    const QString tok = rawPart.trimmed();
    if (tok.isEmpty()) {
      return QStringLiteral("Invalid shortcut syntax near '+'.");
    }
    const QString upper = tok.toUpper();
    if (isModifierToken(upper)) {
      const QString canon = canonicalModifier(upper);
      if (!mods.contains(canon)) mods.append(canon);
    } else {
      if (!keyToken.isEmpty()) {
        return QStringLiteral("Specify a single main key with optional modifiers.");
      }
      if (std::any_of(tok.begin(), tok.end(), [](QChar c) { return c.isSpace(); })) {
        return QStringLiteral("Key name cannot contain spaces.");
      }
      keyToken = (tok.size() == 1 && tok.at(0).isLetter()) ? tok.toUpper() : tok;
    }
  }

  if (keyToken.isEmpty()) {
    return QStringLiteral("Add a non-modifier key (for example, SUPER + SHIFT + K).");
  }

  static const QStringList kModOrder = {
      QStringLiteral("SUPER"),
      QStringLiteral("CTRL"),
      QStringLiteral("ALT"),
      QStringLiteral("SHIFT"),
  };
  QStringList ordered;
  for (const QString& m : kModOrder) {
    if (mods.contains(m)) ordered.append(m);
  }
  ordered.append(keyToken);
  normalizedOut = ordered.join(QStringLiteral(" + "));
  return {};
}

QString keyToHyprName(int key) {
  if (key >= Qt::Key_A && key <= Qt::Key_Z) {
    return QString(QChar(static_cast<ushort>('A' + (key - Qt::Key_A))));
  }
  if (key >= Qt::Key_0 && key <= Qt::Key_9) {
    return QString(QChar(static_cast<ushort>('0' + (key - Qt::Key_0))));
  }
  if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
    return QStringLiteral("F%1").arg(1 + (key - Qt::Key_F1));
  }

  switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:       return QStringLiteral("Return");
    case Qt::Key_Space:       return QStringLiteral("Space");
    case Qt::Key_Tab:
    case Qt::Key_Backtab:     return QStringLiteral("TAB");
    case Qt::Key_Backspace:   return QStringLiteral("BackSpace");
    case Qt::Key_Delete:      return QStringLiteral("Delete");
    case Qt::Key_Insert:      return QStringLiteral("Insert");
    case Qt::Key_Home:        return QStringLiteral("Home");
    case Qt::Key_End:         return QStringLiteral("End");
    case Qt::Key_PageUp:      return QStringLiteral("Prior");
    case Qt::Key_PageDown:    return QStringLiteral("Next");
    case Qt::Key_Left:        return QStringLiteral("Left");
    case Qt::Key_Right:       return QStringLiteral("Right");
    case Qt::Key_Up:          return QStringLiteral("Up");
    case Qt::Key_Down:        return QStringLiteral("Down");
    case Qt::Key_Print:                 return QStringLiteral("Print");
    case Qt::Key_MonBrightnessUp:       return QStringLiteral("XF86MonBrightnessUp");
    case Qt::Key_MonBrightnessDown:     return QStringLiteral("XF86MonBrightnessDown");
    case Qt::Key_KeyboardBrightnessUp:  return QStringLiteral("XF86KbdBrightnessUp");
    case Qt::Key_KeyboardBrightnessDown:return QStringLiteral("XF86KbdBrightnessDown");
    case Qt::Key_VolumeUp:              return QStringLiteral("XF86AudioRaiseVolume");
    case Qt::Key_VolumeDown:            return QStringLiteral("XF86AudioLowerVolume");
    case Qt::Key_VolumeMute:            return QStringLiteral("XF86AudioMute");
    case Qt::Key_MicMute:               return QStringLiteral("XF86AudioMicMute");
    case Qt::Key_MediaPlay:             return QStringLiteral("XF86AudioPlay");
    case Qt::Key_MediaPause:            return QStringLiteral("XF86AudioPause");
    case Qt::Key_MediaTogglePlayPause:  return QStringLiteral("XF86AudioPlay");
    case Qt::Key_MediaStop:             return QStringLiteral("XF86AudioStop");
    case Qt::Key_MediaNext:             return QStringLiteral("XF86AudioNext");
    case Qt::Key_MediaPrevious:         return QStringLiteral("XF86AudioPrev");
    case Qt::Key_Comma:       return QStringLiteral("comma");
    case Qt::Key_Period:      return QStringLiteral("period");
    case Qt::Key_Minus:       return QStringLiteral("minus");
    case Qt::Key_Equal:       return QStringLiteral("equal");
    case Qt::Key_Plus:        return QStringLiteral("plus");
    case Qt::Key_Slash:       return QStringLiteral("slash");
    case Qt::Key_Backslash:   return QStringLiteral("backslash");
    case Qt::Key_Semicolon:   return QStringLiteral("semicolon");
    case Qt::Key_Apostrophe:  return QStringLiteral("apostrophe");
    case Qt::Key_BracketLeft: return QStringLiteral("bracketleft");
    case Qt::Key_BracketRight:return QStringLiteral("bracketright");
    case Qt::Key_QuoteLeft:   return QStringLiteral("grave");
    default:                  break;
  }

  const QString portable = QKeySequence(key).toString(QKeySequence::PortableText).trimmed();
  return portable;
}

bool isStandaloneModifierKey(int key) {
  switch (key) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Meta:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_Hyper_L:
    case Qt::Key_Hyper_R:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_ScrollLock:
    case Qt::Key_unknown:
      return true;
    default:
      return false;
  }
}

QString formatCapturedChord(int key, Qt::KeyboardModifiers mods) {
  if (isStandaloneModifierKey(key)) return {};
  const QString keyName = keyToHyprName(key);
  if (keyName.isEmpty()) return {};

  QStringList parts;
  if (mods.testFlag(Qt::MetaModifier)) parts.append(QStringLiteral("SUPER"));
  if (mods.testFlag(Qt::ControlModifier)) parts.append(QStringLiteral("CTRL"));
  if (mods.testFlag(Qt::AltModifier)) parts.append(QStringLiteral("ALT"));
  if (mods.testFlag(Qt::ShiftModifier)) parts.append(QStringLiteral("SHIFT"));
  parts.append(keyName);
  return parts.join(QStringLiteral(" + "));
}

template <typename Fn>
bool runShortcutMutation(ShortcutsBridge* bridge, Fn&& fn) {
  if (!bridge) return false;
  bool failed = false;
  const QMetaObject::Connection conn =
      QObject::connect(bridge, &ShortcutsBridge::errorOccurred,
                       [&failed](const QString&) { failed = true; });
  fn(bridge);
  QObject::disconnect(conn);
  return !failed;
}

void attachKeyCapture(EntryRow* entry, Chip* captureChip, ShortcutLabel* preview,
                      std::shared_ptr<bool> capturing, QPointer<FlexItem> safeCard,
                      qreal dialogWidth) {
  if (!entry || !entry->textField()) return;
  QPointer<EntryRow> safeEntry(entry);
  QPointer<Chip> safeChip(captureChip);
  QPointer<ShortcutLabel> safePreview(preview);

  auto syncPreview = [safePreview](const QString& text) {
    if (!safePreview) return;
    QString normalized;
    const QString err = validateAndNormalizeChord(text, normalized);
    if (err.isEmpty() && !normalized.isEmpty()) {
      safePreview->setShortcut(normalized);
      safePreview->setVisibleInLayout(true);
    } else {
      safePreview->setKeys({});
      safePreview->setVisibleInLayout(false);
    }
  };

  syncPreview(entry->text());

  entry->setOnTextChanged([safeEntry, safeCard, dialogWidth, syncPreview](const QString& text) {
    syncPreview(text);
    if (!safeEntry) return;
    if (text.trimmed().isEmpty()) {
      safeEntry->setErrorText({});
      syncModalCardHeight(safeCard, dialogWidth);
      return;
    }
    QString normalized;
    safeEntry->setErrorText(validateAndNormalizeChord(text, normalized));
    syncModalCardHeight(safeCard, dialogWidth);
  });

  if (captureChip) {
    captureChip->setOnToggled([safeEntry, safeChip, capturing](bool on) {
      *capturing = on;
      if (safeChip) {
        safeChip->setText(on ? QStringLiteral("Listening for keys…") : QStringLiteral("Capture keys"));
      }
      if (on && safeEntry && safeEntry->textField()) {
        safeEntry->textField()->focusInput();
      }
    });
  }

  entry->textField()->setOnKeyPressed(
      [safeEntry, safeChip, safeCard, dialogWidth, capturing, syncPreview](
          int key, Qt::KeyboardModifiers mods) -> bool {
        if (!*capturing) return false;

        if (key == Qt::Key_Escape && mods == Qt::NoModifier) {
          *capturing = false;
          if (safeChip) {
            safeChip->setChecked(false);
            safeChip->setText(QStringLiteral("Capture keys"));
          }
          return true;
        }
        if ((key == Qt::Key_Backspace || key == Qt::Key_Delete) && mods == Qt::NoModifier) {
          if (safeEntry) {
            safeEntry->setText({});
            safeEntry->setErrorText({});
            syncModalCardHeight(safeCard, dialogWidth);
          }
          syncPreview({});
          return true;
        }
        if (isStandaloneModifierKey(key)) return true;

        const QString captured = formatCapturedChord(key, mods);
        if (captured.isEmpty()) return true;

        if (safeEntry) {
          safeEntry->setText(captured);
          safeEntry->setErrorText({});
          syncModalCardHeight(safeCard, dialogWidth);
        }
        syncPreview(captured);
        return true;
      });
}

void openSetShortcutDialog(Window* win, SettingsBackend* be, const ShortcutEntry& item,
                           std::function<void(const QString&)> showToast) {
  if (!win || !be) return;
  QPointer<Window> safeWin(win);
  QPointer<SettingsBackend> safeBe(be);
  const qreal dialogWidth = 440.0;
  const qreal btnRadius = Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md);

  auto capturing = std::make_shared<bool>(true);
  EntryRow* chordEntry = nullptr;
  Chip* captureChip = nullptr;
  ShortcutLabel* preview = nullptr;
  Button* useDefBtn = nullptr;
  Button* disableBtn = nullptr;
  Button* saveBtn = nullptr;

  const QString subtitleText =
      (!item.custom && !item.defaultChord.isEmpty())
          ? QStringLiteral("%1 · Default: %2").arg(item.title, item.defaultChord)
          : item.title;

  auto* card =
      lerp::kit::ui::VStack()
          .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
          .padding(Tokens::Space::Xl, Tokens::Space::Xl)
          .spacing(Tokens::Space::Md)
          .fixedWidth(dialogWidth)
          .children(
              lerp::kit::ui::VStack()
                  .spacing(Tokens::Space::Xs)
                  .children(
                      lerp::kit::ui::Text(QStringLiteral("Set Shortcut"))
                          .font(Tokens::Type::Title, QFont::DemiBold)
                          .color(ColorRole::Text),
                      lerp::kit::ui::Text(subtitleText)
                          .fontSize(Tokens::Type::BodySm)
                          .color(ColorRole::TextMuted)
                          .wrap(true)
                          .maxLines(2)),
              lerp::kit::ui::HStack()
                  .align(FlexAlign::Center)
                  .spacing(Tokens::Space::Sm)
                  .children(
                      lerp::kit::ui::Chip(QStringLiteral("Listening for keys…"))
                          .icon(IconId::Keyboard)
                          .checkable(true)
                          .checked(true)
                          .ref(captureChip),
                      lerp::kit::ui::Spacer(1.0),
                      lerp::kit::ui::ShortcutLabel(item.chord)
                          .ref(preview)),
              lerp::kit::ui::VStack()
                  .bg(ColorRole::Surface, Tokens::Radius::Card)
                  .children(
                      lerp::kit::ui::EntryRow(QStringLiteral("Key Combination"))
                          .text(item.chord)
                          .placeholder(QStringLiteral("Press keys or type (e.g. SUPER + SHIFT + K)"))
                          .ref(chordEntry)),
              lerp::kit::ui::When(!item.custom && !item.defaultChord.isEmpty() && item.chord != item.defaultChord,
                                  [&]() {
                                    return lerp::kit::ui::HStack()
                                        .justify(FlexJustify::End)
                                        .children(
                                            lerp::kit::ui::Button(QStringLiteral("Use Default (%1)").arg(item.defaultChord))
                                                .font(Tokens::Type::Caption, QFont::Medium)
                                                .variant(ButtonVariant::Ghost)
                                                .radius(Tokens::Radius::Md)
                                                .controlHeight(Tokens::ControlSize::Sm)
                                                .ref(useDefBtn));
                                  }),
              lerp::kit::ui::HStack()
                  .spacing(Tokens::Space::Sm)
                  .children(
                      lerp::kit::ui::Button(QStringLiteral("Cancel"))
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Secondary)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .grow(1.0)
                          .onClick([safeWin]() {
                            if (safeWin) safeWin->hideOverlay();
                          }),
                      lerp::kit::ui::Button(QStringLiteral("Disable"))
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Utility)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .grow(1.0)
                          .ref(disableBtn),
                      lerp::kit::ui::Button(QStringLiteral("Save"))
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Primary)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .grow(1.0)
                          .ref(saveBtn)))
          .get();

  QPointer<FlexItem> safeCard(card);
  QPointer<EntryRow> safeChord(chordEntry);
  if (useDefBtn) {
    useDefBtn->setOnClick([safeCard, safeChord, dialogWidth, defChord = item.defaultChord]() {
      if (safeChord) {
        safeChord->setText(defChord);
        safeChord->setErrorText({});
        syncModalCardHeight(safeCard, dialogWidth);
      }
    });
  }
  if (disableBtn) {
    disableBtn->setOnClick([safeWin, safeBe, safeChord, id = item.id, fallbackChord = item.chord, showToast]() {
      if (!safeBe) return;
      const QString cur = safeChord ? safeChord->text().trimmed() : fallbackChord;
      if (runShortcutMutation(safeBe->shortcuts(), [&](ShortcutsBridge* sh) {
            sh->setShortcut(id, cur, false);
          })) {
        if (safeWin) safeWin->hideOverlay();
        if (showToast) showToast(QStringLiteral("Shortcut disabled"));
      }
    });
  }
  if (saveBtn) {
    saveBtn->setOnClick([safeWin, safeBe, safeCard, safeChord, dialogWidth, id = item.id, showToast]() {
      if (!safeBe || !safeChord) return;
      QString normalized;
      const QString err = validateAndNormalizeChord(safeChord->text(), normalized);
      if (!err.isEmpty()) {
        safeChord->setErrorText(err);
        syncModalCardHeight(safeCard, dialogWidth);
        return;
      }
      if (runShortcutMutation(safeBe->shortcuts(), [&](ShortcutsBridge* sh) {
            sh->setShortcut(id, normalized, true);
          })) {
        if (safeWin) safeWin->hideOverlay();
        if (showToast) showToast(QStringLiteral("Shortcut saved"));
      }
    });
  }

  attachKeyCapture(chordEntry, captureChip, preview, capturing, safeCard, dialogWidth);
  presentModalCard(win, card, dialogWidth);
  if (chordEntry && chordEntry->textField()) {
    chordEntry->textField()->focusInput();
  }
}

void openAddCustomShortcutDialog(Window* win, SettingsBackend* be,
                                 std::function<void(const QString&)> showToast) {
  if (!win || !be) return;
  QPointer<Window> safeWin(win);
  QPointer<SettingsBackend> safeBe(be);
  const qreal dialogWidth = 440.0;
  const qreal btnRadius = Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md);

  auto capturing = std::make_shared<bool>(false);
  EntryRow* nameEntry = nullptr;
  EntryRow* cmdEntry = nullptr;
  EntryRow* chordEntry = nullptr;
  Chip* captureChip = nullptr;
  ShortcutLabel* preview = nullptr;
  Button* addBtn = nullptr;

  auto* card =
      lerp::kit::ui::VStack()
          .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
          .padding(Tokens::Space::Xl, Tokens::Space::Xl)
          .spacing(Tokens::Space::Md)
          .fixedWidth(dialogWidth)
          .children(
              lerp::kit::ui::VStack()
                  .spacing(Tokens::Space::Xs)
                  .children(
                      lerp::kit::ui::Text(QStringLiteral("Add Custom Shortcut"))
                          .font(Tokens::Type::Title, QFont::DemiBold)
                          .color(ColorRole::Text),
                      lerp::kit::ui::Text(QStringLiteral("Run a command or launch an application with a keyboard shortcut."))
                          .fontSize(Tokens::Type::BodySm)
                          .color(ColorRole::TextMuted)
                          .wrap(true)
                          .maxLines(2)),
              lerp::kit::ui::VStack()
                  .bg(ColorRole::Surface, Tokens::Radius::Card)
                  .children(
                      lerp::kit::ui::EntryRow(QStringLiteral("Name"))
                          .placeholder(QStringLiteral("e.g. Open Calculator"))
                          .ref(nameEntry),
                      lerp::kit::ui::Divider(),
                      lerp::kit::ui::EntryRow(QStringLiteral("Command"))
                          .placeholder(QStringLiteral("e.g. calculator"))
                          .ref(cmdEntry),
                      lerp::kit::ui::Divider(),
                      lerp::kit::ui::EntryRow(QStringLiteral("Shortcut"))
                          .placeholder(QStringLiteral("e.g. SUPER + SHIFT + C"))
                          .ref(chordEntry)),
              lerp::kit::ui::HStack()
                  .align(FlexAlign::Center)
                  .spacing(Tokens::Space::Sm)
                  .children(
                      lerp::kit::ui::Chip(QStringLiteral("Capture keys"))
                          .icon(IconId::Keyboard)
                          .checkable(true)
                          .checked(false)
                          .ref(captureChip),
                      lerp::kit::ui::Spacer(1.0),
                      lerp::kit::ui::ShortcutLabel()
                          .ref(preview)),
              lerp::kit::ui::HStack()
                  .spacing(Tokens::Space::Sm)
                  .children(
                      lerp::kit::ui::Button(QStringLiteral("Cancel"))
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Secondary)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .grow(1.0)
                          .onClick([safeWin]() {
                            if (safeWin) safeWin->hideOverlay();
                          }),
                      lerp::kit::ui::Button(QStringLiteral("Add Shortcut"))
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Primary)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .grow(1.0)
                          .ref(addBtn)))
          .get();

  QPointer<FlexItem> safeCard(card);
  QPointer<EntryRow> safeName(nameEntry);
  QPointer<EntryRow> safeCmd(cmdEntry);
  QPointer<EntryRow> safeChord(chordEntry);
  if (addBtn) {
    addBtn->setOnClick([safeWin, safeBe, safeCard, safeName, safeCmd, safeChord, dialogWidth, showToast]() {
      if (!safeBe || !safeName || !safeCmd || !safeChord) return;
      const QString title = safeName->text().trimmed();
      const QString cmd = safeCmd->text().trimmed();
      bool ok = true;

      if (title.isEmpty() || containsControlChars(title)) {
        safeName->setErrorText(QStringLiteral("Enter a valid shortcut name."));
        ok = false;
      } else {
        safeName->setErrorText({});
      }
      if (cmd.isEmpty() || containsControlChars(cmd)) {
        safeCmd->setErrorText(QStringLiteral("Enter a valid command to run."));
        ok = false;
      } else {
        safeCmd->setErrorText({});
      }
      QString normalized;
      const QString chordErr = validateAndNormalizeChord(safeChord->text(), normalized);
      if (!chordErr.isEmpty()) {
        safeChord->setErrorText(chordErr);
        ok = false;
      } else {
        safeChord->setErrorText({});
      }
      if (!ok) {
        syncModalCardHeight(safeCard, dialogWidth);
        return;
      }

      if (runShortcutMutation(safeBe->shortcuts(), [&](ShortcutsBridge* sh) {
            sh->addCustom(title, normalized, cmd);
          })) {
        if (safeWin) safeWin->hideOverlay();
        if (showToast) showToast(QStringLiteral("Custom shortcut added"));
      }
    });
  }

  attachKeyCapture(chordEntry, captureChip, preview, capturing, safeCard, dialogWidth);
  presentModalCard(win, card, dialogWidth);
  if (nameEntry && nameEntry->textField()) {
    nameEntry->textField()->focusInput();
  }
}

} // namespace

void buildKeyboardShortcutsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* bridge = be->shortcuts();

  struct PageState {
    std::vector<ShortcutEntry> items;
    QString query;
    QString selectedCategory = QStringLiteral("All");
    QStringList categories;
    std::vector<std::pair<QString, QPointer<Chip>>> chips;
    QPointer<WrapBox> chipWrap;
    QPointer<FlexItem> groupsHost;
    bool refreshScheduled = false;
  };
  auto state = std::make_shared<PageState>();
  state->items = parseShortcuts(bridge->list());

  QPointer<QObject> safeScope(ctx.pageScope);
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  const auto showToast = ctx.showToast;

  SearchField* searchField = nullptr;
  auto* topBar =
      lerp::kit::ui::HStack()
          .align(FlexAlign::Center)
          .spacing(Tokens::Space::Sm)
          .children(
              lerp::kit::ui::SearchField(QStringLiteral("Search shortcuts…"))
                  .showNavigation(false)
                  .grow(1.0)
                  .ref(searchField),
              lerp::kit::ui::Button(QStringLiteral("Add Custom Shortcut…"))
                  .icon(IconId::Plus)
                  .font(Tokens::Type::BodySm, QFont::Medium)
                  .variant(ButtonVariant::Primary)
                  .radius(Tokens::Radius::Md)
                  .controlHeight(Tokens::ControlSize::Md)
                  .onClick([safeWin, safeBe, showToast]() {
                    openAddCustomShortcutDialog(safeWin, safeBe, showToast);
                  }))
          .get();
  root->addChild(topBar, 0.0);

  auto* chipWrap = lerp::kit::ui::WrapBox()
                       .spacing(Tokens::Space::Xs, Tokens::Space::Xs)
                       .get();
  state->chipWrap = chipWrap;
  root->addChild(chipWrap, 0.0);

  auto* groupsHost = lerp::kit::ui::VStack()
                         .spacing(Tokens::Space::Lg)
                         .get();
  state->groupsHost = groupsHost;
  root->addChild(groupsHost, 0.0);

  auto* resetGroup = makeGroup(root);
  addButtonRow(
      resetGroup, QStringLiteral("Reset All Shortcuts…"), RowTone::Destructive,
      [safeWin, safeBe, showToast]() {
        if (!safeWin || !safeBe) return;
        showAlertDialog(
            safeWin,
            {
                .icon = IconId::RotateCcw,
                .heading = QStringLiteral("Reset All Shortcuts?"),
                .body = QStringLiteral("Restore all built-in keyboard shortcuts to their default key combinations. Custom shortcuts will be kept."),
                .responses = {
                    {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
                    {QStringLiteral("reset"), QStringLiteral("Reset Shortcuts"), RowTone::Destructive, true},
                },
                .onResponse = [safeBe, showToast](const QString& resp) {
                  if (resp == QLatin1String("reset") && safeBe) {
                    if (runShortcutMutation(safeBe->shortcuts(), [](ShortcutsBridge* sh) {
                          sh->restoreDefaults();
                        })) {
                      if (showToast) showToast(QStringLiteral("Shortcuts restored to defaults"));
                    }
                  }
                },
            });
      },
      IconId::RotateCcw);

  auto renderGroups = std::make_shared<std::function<void()>>();
  auto renderChips = std::make_shared<std::function<void()>>();

  *renderGroups = [state, safeWin, safeBe, showToast]() {
    if (!state->groupsHost) return;
    state->groupsHost->clearChildren();

    const QString needle = state->query.trimmed().toLower();
    const QString activeCat = state->selectedCategory;

    std::vector<QString> groupOrder;
    QSet<QString> seenGroups;
    std::vector<ShortcutEntry> filtered;
    filtered.reserve(state->items.size());

    for (const auto& item : state->items) {
      const QString displayCat = item.custom ? QStringLiteral("Custom") : item.category;
      if (activeCat == QLatin1String("Custom")) {
        if (!item.custom) continue;
      } else if (activeCat != QLatin1String("All")) {
        if (item.custom || item.category != activeCat) continue;
      }

      if (!needle.isEmpty()) {
        const bool match = item.title.toLower().contains(needle) ||
                           item.category.toLower().contains(needle) ||
                           displayCat.toLower().contains(needle) ||
                           item.chord.toLower().contains(needle) ||
                           item.command.toLower().contains(needle);
        if (!match) continue;
      }

      if (!seenGroups.contains(displayCat)) {
        seenGroups.insert(displayCat);
        groupOrder.push_back(displayCat);
      }
      filtered.push_back(item);
    }

    if (filtered.empty()) {
      if (activeCat == QLatin1String("Custom") && needle.isEmpty()) {
        makeStatusCard(
            state->groupsHost, IconId::Command, QStringLiteral("No Custom Shortcuts"),
            QStringLiteral("Create a custom shortcut to launch apps or run shell commands from anywhere."),
            QStringLiteral("Add Custom Shortcut…"),
            [safeWin, safeBe, showToast]() {
              openAddCustomShortcutDialog(safeWin, safeBe, showToast);
            });
      } else {
        makeStatusCard(
            state->groupsHost, IconId::Search, QStringLiteral("No Matching Shortcuts"),
            QStringLiteral("Try a different search query or switch category filters."));
      }
      relayoutAncestors(state->groupsHost);
      return;
    }

    for (const QString& catName : groupOrder) {
      auto* grp = makeGroup(state->groupsHost, catName);
      for (const auto& item : filtered) {
        const QString displayCat = item.custom ? QStringLiteral("Custom") : item.category;
        if (displayCat != catName) continue;

        QString subtitle;
        if (item.custom) {
          subtitle = item.command;
        } else if (item.modified && !item.defaultChord.isEmpty()) {
          subtitle = QStringLiteral("Modified · Default: %1").arg(item.defaultChord);
        }

        Switch* rowSwitch = nullptr;
        auto* controls =
            lerp::kit::ui::HStack()
                .align(FlexAlign::Center)
                .spacing(Tokens::Space::Sm)
                .children(
                    lerp::kit::ui::When(item.enabled && !item.chord.isEmpty(),
                                        [&]() { return lerp::kit::ui::ShortcutLabel(item.chord); }),
                    lerp::kit::ui::When(!item.enabled || item.chord.isEmpty(),
                                        [&]() {
                                          return lerp::kit::ui::Child(
                                              makeStatusPill(QStringLiteral("Disabled"), ColorRole::SurfaceHigh,
                                                             ColorRole::TextSubtle),
                                              0.0);
                                        }),
                    lerp::kit::ui::Switch()
                        .checked(item.enabled)
                        .ref(rowSwitch),
                    lerp::kit::ui::Child(
                        makeActionButton(QStringLiteral("Edit"), ButtonVariant::Utility,
                                         [safeWin, safeBe, item, showToast]() {
                                           openSetShortcutDialog(safeWin, safeBe, item, showToast);
                                         },
                                         Tokens::ControlSize::Sm),
                        0.0),
                    lerp::kit::ui::When(item.custom, [&]() {
                      return lerp::kit::ui::Child(
                          makeActionButton(QStringLiteral("Remove"), ButtonVariant::Danger,
                                           [safeBe, id = item.id, showToast]() {
                                             if (!safeBe) return;
                                             if (runShortcutMutation(safeBe->shortcuts(), [&](ShortcutsBridge* sh) {
                                                   sh->removeCustom(id);
                                                 })) {
                                               if (showToast) showToast(QStringLiteral("Custom shortcut removed"));
                                             }
                                           },
                                           Tokens::ControlSize::Sm),
                          0.0);
                    }))
                .get();

        if (rowSwitch) {
          QPointer<Switch> safeSwitch(rowSwitch);
          rowSwitch->setOnToggled([safeWin, safeBe, safeSwitch, item, showToast](bool on) {
            if (!safeBe) return;
            if (on && item.chord.isEmpty()) {
              if (!item.custom && !item.defaultChord.isEmpty()) {
                if (runShortcutMutation(safeBe->shortcuts(), [&](ShortcutsBridge* sh) {
                      sh->setShortcut(item.id, item.defaultChord, true);
                    })) {
                  if (showToast) showToast(QStringLiteral("Shortcut enabled"));
                } else if (safeSwitch) {
                  safeSwitch->setChecked(false);
                }
              } else {
                if (safeSwitch) safeSwitch->setChecked(false);
                openSetShortcutDialog(safeWin, safeBe, item, showToast);
              }
              return;
            }
            if (!runShortcutMutation(safeBe->shortcuts(), [&](ShortcutsBridge* sh) {
                  sh->setShortcut(item.id, item.chord, on);
                })) {
              if (safeSwitch) safeSwitch->setChecked(!on);
            }
          });
        }

        addActionRow(grp, item.title, subtitle, controls);
      }
    }

    relayoutAncestors(state->groupsHost);
  };

  *renderChips = [state, renderGroups]() {
    if (!state->chipWrap) return;

    QStringList discovered;
    discovered.append(QStringLiteral("All"));
    for (const auto& item : state->items) {
      if (item.custom || item.category.isEmpty()) continue;
      if (!discovered.contains(item.category)) {
        discovered.append(item.category);
      }
    }
    discovered.append(QStringLiteral("Custom"));

    if (!discovered.contains(state->selectedCategory)) {
      state->selectedCategory = QStringLiteral("All");
    }

    if (discovered == state->categories && !state->chips.empty()) {
      for (const auto& [cat, chipPtr] : state->chips) {
        if (chipPtr) chipPtr->setChecked(cat == state->selectedCategory);
      }
      return;
    }

    state->categories = discovered;
    state->chips.clear();
    state->chipWrap->clearChildren();

    for (const QString& cat : discovered) {
      auto* chip = lerp::kit::ui::Chip(cat)
                       .checkable(true)
                       .checked(cat == state->selectedCategory)
                       .get();
      chip->setOnToggled([state, cat, renderGroups](bool) {
        state->selectedCategory = cat;
        for (const auto& [otherCat, chipPtr] : state->chips) {
          if (chipPtr) chipPtr->setChecked(otherCat == cat);
        }
        (*renderGroups)();
      });
      state->chipWrap->addChild(chip);
      state->chips.emplace_back(cat, QPointer<Chip>(chip));
    }

    relayoutAncestors(state->chipWrap);
  };

  auto scheduleReload = [state, safeScope, safeBe, renderChips, renderGroups]() {
    if (!safeScope || state->refreshScheduled) return;
    state->refreshScheduled = true;
    QTimer::singleShot(0, safeScope, [state, safeScope, safeBe, renderChips, renderGroups]() {
      state->refreshScheduled = false;
      if (!safeScope || !safeBe) return;
      state->items = parseShortcuts(safeBe->shortcuts()->list());
      (*renderChips)();
      (*renderGroups)();
    });
  };

  if (searchField) {
    searchField->setOnTextChanged([state, renderGroups](const QString& text) {
      state->query = text;
      (*renderGroups)();
    });
  }

  QObject::connect(bridge, &ShortcutsBridge::shortcutsChanged, ctx.pageScope, scheduleReload);
  QObject::connect(bridge, &ShortcutsBridge::listReady, ctx.pageScope,
                   [state, safeScope, renderChips, renderGroups](const QVariantList& list) {
                     if (!safeScope) return;
                     state->items = parseShortcuts(list);
                     (*renderChips)();
                     (*renderGroups)();
                   });
  QObject::connect(bridge, &ShortcutsBridge::errorOccurred, ctx.pageScope,
                   [safeScope, showToast](const QString& msg) {
                     if (safeScope && showToast && !msg.isEmpty()) showToast(msg);
                   });

  (*renderChips)();
  (*renderGroups)();
}

} // namespace lerp::settings
