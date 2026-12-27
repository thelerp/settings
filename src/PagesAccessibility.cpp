#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "A11yBridge.h"
#include "AudioBridge.h"
#include "GSettingsBridge.h"

#include <lerp/kit/UI.hpp>

#include <QPointer>
#include <QString>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

int ttsRateToWpm(double rate) noexcept {
  return std::clamp(static_cast<int>(std::lround(rate * 175.0)), 80, 320);
}

int indexForValue(const std::vector<QString>& keys, const QString& value, int fallback = 0) {
  for (int i = 0; i < static_cast<int>(keys.size()); ++i) {
    if (keys[static_cast<std::size_t>(i)] == value) return i;
  }
  return fallback;
}

QString shaderModeForSchema(const QString& schemaMode) {
  return (schemaMode == QLatin1String("all") || schemaMode == QLatin1String("classic"))
             ? QStringLiteral("classic")
             : QStringLiteral("smart");
}

} // namespace

void buildAccessibilityPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& bar = be->settings().bar();

  auto* menuGroup = makeGroup(root);
  menuGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Always Show Accessibility Menu"))
          .subtitle(QStringLiteral("Show quick accessibility toggles in the top bar"))
          .icon(IconId::Accessibility, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(bar.showA11yMenu, ctx.pageScope))
          .get());

  auto* catGroup = makeGroup(root, QStringLiteral("Categories"));
  auto nav = ctx.navigate;
  auto openSubpage = [nav](const QString& routeId) {
    return [nav, routeId]() {
      if (nav) nav(routeId, {});
    };
  };

  addNavRow(catGroup, QStringLiteral("Seeing"),
            QStringLiteral("Contrast, motion, cursor size, color inversion, screen reader"),
            {}, IconId::Eye, openSubpage(QStringLiteral("a11y-seeing")));
  addNavRow(catGroup, QStringLiteral("Hearing"),
            QStringLiteral("Mono audio, overamplification, visual alerts"),
            {}, IconId::Volume, openSubpage(QStringLiteral("a11y-hearing")));
  addNavRow(catGroup, QStringLiteral("Typing"),
            QStringLiteral("Screen keyboard, cursor blinking, typing assist"),
            {}, IconId::Keyboard, openSubpage(QStringLiteral("a11y-typing")));
  addNavRow(catGroup, QStringLiteral("Pointing & Clicking"),
            QStringLiteral("Focus on hover, pointer location, button layout"),
            {}, IconId::Mouse, openSubpage(QStringLiteral("a11y-pointing")));
  addNavRow(catGroup, QStringLiteral("Zoom"),
            QStringLiteral("Desktop magnification, zoom shortcuts, tracking"),
            {}, IconId::Search, openSubpage(QStringLiteral("a11y-zoom")));
}

void buildA11ySeeingPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* a11y = be->a11y();
  auto& s = be->settings();
  auto& a11ySet = s.accessibility();

  QPointer<SettingsBackend> safeBe(be);
  QPointer<A11yBridge> safeA11y(a11y);

  auto* speechGroup = makeGroup(root, QStringLiteral("Screen Reader & Speech"));
  auto* orcaRow = addSwitchRow(
      speechGroup, QStringLiteral("Screen Reader (Orca)"),
      QStringLiteral("Read focused windows and UI controls aloud"), false,
      [safeA11y](bool on) {
        if (auto* bridge = safeA11y.data()) bridge->setOrca(on);
      },
      IconId::Speaker);

  speechGroup->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Speech Rate"))
          .subtitle(QStringLiteral("Speaking speed for screen reader and voice previews"))
          .range(0.5, 2.5)
          .step(0.1)
          .decimals(1)
          .unitSuffix(QStringLiteral("×"))
          .sliderWidth(kNativeSliderWidth)
          .bindValue(SettingsCore::bindDebounced(a11ySet.ttsRate, ctx.pageScope))
          .get());

  a11ySet.ttsRate.observe(ctx.pageScope, [safeA11y](double rate) {
    if (auto* bridge = safeA11y.data()) {
      bridge->saveSpeech(QStringLiteral("rate"), QString::number(ttsRateToWpm(rate)));
    }
  });

  addActionRow(
      speechGroup, QStringLiteral("Test Speech Synthesis"),
      QStringLiteral("Play a short voice preview using the active speech engine"),
      makeActionButton(
          QStringLiteral("Speak Sample"), ButtonVariant::Utility,
          [safeA11y]() {
            if (auto* bridge = safeA11y.data()) bridge->speak(QStringLiteral("sample"));
          },
          Tokens::ControlSize::Sm),
      IconId::Volume);

  auto* visualGroup = makeGroup(root, QStringLiteral("Visual"));
  visualGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("High Contrast"))
          .subtitle(QStringLiteral("Increase surface and text contrast for sharper legibility"))
          .icon(IconId::Contrast, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.appearance().highContrast, ctx.pageScope))
          .get());
  visualGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Reduce Transparency"))
          .subtitle(QStringLiteral("Replace frosted blur with solid opaque surfaces"))
          .bindChecked(SettingsCore::bind(s.glass().reduceTransparency, ctx.pageScope))
          .get());
  visualGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Reduce Motion"))
          .subtitle(QStringLiteral("Disable smooth animations and window transitions"))
          .bindChecked(SettingsCore::bind(s.appearance().reduceMotion, ctx.pageScope))
          .get());

  auto* bordersRow = addSwitchRow(
      visualGroup, QStringLiteral("High-Visibility Window Borders"),
      QStringLiteral("Draw thicker, brighter borders around focused windows"),
      a11ySet.showBorders.get(),
      [safeBe, safeA11y](bool on) {
        if (auto* b = safeBe.data()) b->settings().accessibility().showBorders.set(on);
        if (auto* bridge = safeA11y.data()) bridge->setBorders(on);
      });

  QPointer<SwitchRow> safeBorders(bordersRow);
  a11ySet.showBorders.observe(ctx.pageScope, [safeBorders](bool on) {
    if (auto* row = safeBorders.data()) row->setChecked(on);
  });

  const int curCursorSz = std::clamp(be->currentCursorSize(), 18, 64);
  auto pendingCursorSz = std::make_shared<int>(curCursorSz);
  auto* cursorTimer = new QTimer(ctx.pageScope);
  cursorTimer->setSingleShot(true);
  cursorTimer->setInterval(100);
  QObject::connect(cursorTimer, &QTimer::timeout, ctx.pageScope, [safeBe, pendingCursorSz]() {
    auto* b = safeBe.data();
    if (!b) return;
    const int sz = *pendingCursorSz;
    if (sz != b->currentCursorSize()) {
      b->applyGlobalCursor(b->currentCursorTheme(), sz);
    }
  });
  QPointer<QTimer> safeCursorTimer(cursorTimer);

  auto* cursorRow = addNativeSliderRow(
      visualGroup, QStringLiteral("Cursor Size"),
      QStringLiteral("Scale pointer size across displays"),
      18, 64, 2, curCursorSz, QStringLiteral(" px"), 0,
      [pendingCursorSz, safeCursorTimer](double v) {
        *pendingCursorSz = std::clamp(static_cast<int>(std::lround(v)), 18, 64);
        if (auto* t = safeCursorTimer.data()) t->start();
      });

  QPointer<SliderRow> safeCursor(cursorRow);
  s.appearance().cursorSize.observe(ctx.pageScope, [safeCursor](int sz) {
    if (auto* row = safeCursor.data()) row->setValue(std::clamp(sz, 18, 64));
  });

  auto* filterGroup = makeGroup(root, QStringLiteral("Color Filters"));
  const std::vector<QString> modeLabels = {
      QStringLiteral("Smart"),
      QStringLiteral("Classic"),
  };
  const std::vector<QString> modeKeys = {
      QStringLiteral("smart"),
      QStringLiteral("all"),
  };

  const bool initialInvert = a11ySet.invert.get();
  const int initialModeIdx =
      (shaderModeForSchema(a11ySet.invertMode.get()) == QLatin1String("classic")) ? 1 : 0;

  auto* invertRow = addSwitchRow(
      filterGroup, QStringLiteral("Invert Colors"),
      QStringLiteral("Invert display colors using a compositor screen shader"), initialInvert,
      nullptr, IconId::Eye);

  auto* modeRow = addComboRow(
      filterGroup, QStringLiteral("Inversion Mode"),
      QStringLiteral("Smart preserves natural luminance; Classic inverts all channels"),
      modeLabels, initialModeIdx,
      [safeBe, safeA11y, modeKeys](int i) {
        if (i < 0 || i >= static_cast<int>(modeKeys.size())) return;
        const QString schemaMode = modeKeys[static_cast<std::size_t>(i)];
        bool invertActive = false;
        if (auto* b = safeBe.data()) {
          auto& acc = b->settings().accessibility();
          acc.invertMode.set(schemaMode);
          invertActive = acc.invert.get();
        }
        if (auto* bridge = safeA11y.data(); bridge && invertActive) {
          bridge->setShader(shaderModeForSchema(schemaMode));
        }
      });
  modeRow->setEnabled(initialInvert);

  QPointer<SwitchRow> safeInvert(invertRow);
  QPointer<ComboRow> safeMode(modeRow);
  invertRow->setOnToggled([safeBe, safeA11y](bool on) {
    QString mode = QStringLiteral("smart");
    if (auto* b = safeBe.data()) {
      auto& acc = b->settings().accessibility();
      acc.invert.set(on);
      mode = acc.invertMode.get();
    }
    if (auto* bridge = safeA11y.data()) {
      bridge->setShader(on ? shaderModeForSchema(mode) : QStringLiteral("off"));
    }
  });

  a11ySet.invert.observe(ctx.pageScope, [safeInvert, safeMode](bool on) {
    if (auto* row = safeInvert.data()) row->setChecked(on);
    if (auto* row = safeMode.data()) row->setEnabled(on);
  });
  a11ySet.invertMode.observe(ctx.pageScope, [safeMode](const QString& mode) {
    auto* row = safeMode.data();
    if (!row) return;
    const int idx = (shaderModeForSchema(mode) == QLatin1String("classic")) ? 1 : 0;
    row->setSelectedIndex(idx);
  });

  QPointer<SwitchRow> safeOrca(orcaRow);
  QObject::connect(a11y, &A11yBridge::speechStatusReady, ctx.pageScope,
                   [safeOrca](const QVariantMap& st) {
                     if (auto* row = safeOrca.data()) {
                       row->setChecked(st.value(QStringLiteral("orcaRunning")).toBool());
                     }
                   });

  auto toast = ctx.showToast;
  QObject::connect(a11y, &A11yBridge::speakFinished, ctx.pageScope,
                   [toast](bool ok, const QString& error) {
                     if (!ok && !error.isEmpty() && toast) toast(error);
                   });

  a11y->refreshSpeechStatus();
}

void buildA11yHearingPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* audio = be->audio();
  auto& s = be->settings();
  auto& a11ySet = s.accessibility();

  QPointer<SettingsBackend> safeBe(be);
  QPointer<Window> safeWin(ctx.win);

  auto* audioGroup = makeGroup(root, QStringLiteral("Audio"));
  auto* monoRow = addSwitchRow(
      audioGroup, QStringLiteral("Mono Audio"),
      QStringLiteral("Combine left and right audio channels into a single mono stream"),
      a11ySet.monoAudio.get(),
      [safeBe](bool on) {
        auto* b = safeBe.data();
        if (!b) return;
        b->settings().accessibility().monoAudio.set(on);
        b->setMonoAudioAsync(on);
      },
      IconId::Volume);

  QPointer<SwitchRow> safeMono(monoRow);
  a11ySet.monoAudio.observe(ctx.pageScope, [safeMono](bool on) {
    if (auto* row = safeMono.data()) row->setChecked(on);
  });

  audioGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Overamplification"))
          .subtitle(QStringLiteral("Allow output volume up to 150%"))
          .icon(IconId::Speaker, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.system().overamplification, ctx.pageScope))
          .get());

  auto nav = ctx.navigate;
  addNavRow(audioGroup, QStringLiteral("Sound Settings"),
            QStringLiteral("Output devices, balance, alert sounds, and volume levels"),
            {}, IconId::Sliders, [nav]() {
              if (nav) nav(QStringLiteral("sound"), {});
            });

  auto* alertsGroup = makeGroup(root, QStringLiteral("Visual Alerts"));
  const std::vector<QString> areaLabels = {
      QStringLiteral("Entire Screen"),
      QStringLiteral("Window"),
  };
  const std::vector<QString> areaKeys = {
      QStringLiteral("screen"),
      QStringLiteral("window"),
  };

  const bool initialAlerts = a11ySet.visualAlerts.get();
  const int initialAreaIdx = indexForValue(areaKeys, a11ySet.visualAlertArea.get(), 0);

  alertsGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Visual Alerts"))
          .subtitle(QStringLiteral("Flash the screen or active window when an alert sound plays"))
          .icon(IconId::Bell, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(a11ySet.visualAlerts, ctx.pageScope))
          .get());

  auto* areaRow = addComboRow(
      alertsGroup, QStringLiteral("Flash Area"),
      QStringLiteral("Choose which area flashes on alert notifications"),
      areaLabels, initialAreaIdx,
      [safeBe, areaKeys](int i) {
        auto* b = safeBe.data();
        if (!b || i < 0 || i >= static_cast<int>(areaKeys.size())) return;
        b->settings().accessibility().visualAlertArea.set(areaKeys[static_cast<std::size_t>(i)]);
      });
  areaRow->setEnabled(initialAlerts);

  QPointer<ComboRow> safeArea(areaRow);
  a11ySet.visualAlerts.observe(ctx.pageScope, [safeArea](bool on) {
    if (auto* row = safeArea.data()) row->setEnabled(on);
  });
  a11ySet.visualAlertArea.observe(ctx.pageScope, [safeArea, areaKeys](const QString& area) {
    if (auto* row = safeArea.data()) row->setSelectedIndex(indexForValue(areaKeys, area, 0));
  });

  auto toast = ctx.showToast;
  addActionRow(
      alertsGroup, QStringLiteral("Test Visual Alert"),
      QStringLiteral("Preview visual alert feedback in this window"),
      makeActionButton(
          QStringLiteral("Test Flash"), ButtonVariant::Utility,
          [safeBe, safeWin, toast]() {
            auto* b = safeBe.data();
            const bool windowMode =
                b && b->settings().accessibility().visualAlertArea.get() == QLatin1String("window");
            if (toast) {
              toast(windowMode ? QStringLiteral("Visual alert (Window)")
                               : QStringLiteral("Visual alert (Entire Screen)"));
            }
            const bool reduceMotion = b && b->settings().appearance().reduceMotion.get();
            auto* win = safeWin.data();
            if (!reduceMotion && win && win->contentRoot()) {
              QPointer<FlexItem> safeContent(win->contentRoot());
              Motion::toOpacity(safeContent.data(), 0.78, 90, QEasingCurve::OutCubic, [safeContent]() {
                if (auto* content = safeContent.data()) {
                  Motion::toOpacity(content, 1.0, 180, QEasingCurve::OutCubic);
                }
              });
            }
          },
          Tokens::ControlSize::Sm));

  QObject::connect(audio, &AudioBridge::audioA11yStatusReady, ctx.pageScope,
                   [safeMono](const QVariantMap& st) {
                     auto* row = safeMono.data();
                     if (!row) return;
                     const bool active = st.value(QStringLiteral("monoActive"),
                                                  st.value(QStringLiteral("mono"), false))
                                             .toBool();
                     row->setChecked(active);
                   });
  audio->refreshAudioA11yStatus();
}

void buildA11yTypingPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* a11y = be->a11y();
  auto& a11ySet = be->settings().accessibility();

  QPointer<SettingsBackend> safeBe(be);
  QPointer<A11yBridge> safeA11y(a11y);

  auto* oskGroup = makeGroup(root, QStringLiteral("On-Screen Keyboard"));
  auto* oskRow = addSwitchRow(
      oskGroup, QStringLiteral("Screen Keyboard"),
      QStringLiteral("Show an on-screen keyboard for touch or pointer input"),
      a11ySet.screenKeyboard.get(),
      [safeBe](bool on) {
        auto* b = safeBe.data();
        if (!b) return;
        b->settings().accessibility().screenKeyboard.set(on);
        if (auto* gs = b->gsettings()) gs->setOskEnabled(on);
      },
      IconId::Keyboard);

  QPointer<SwitchRow> safeOsk(oskRow);
  a11ySet.screenKeyboard.observe(ctx.pageScope, [safeOsk](bool on) {
    if (auto* row = safeOsk.data()) row->setChecked(on);
  });

  auto* speakRow = addSwitchRow(
      oskGroup, QStringLiteral("Speak Shortcut Hints"),
      QStringLiteral("Announce accessibility shortcut changes using speech synthesis"),
      a11ySet.speakShortcuts.get(),
      [safeBe, safeA11y](bool on) {
        if (auto* b = safeBe.data()) b->settings().accessibility().speakShortcuts.set(on);
        if (auto* bridge = safeA11y.data()) bridge->setShortcutSpeak(on);
      },
      IconId::Speaker);

  QPointer<SwitchRow> safeSpeak(speakRow);
  a11ySet.speakShortcuts.observe(ctx.pageScope, [safeSpeak](bool on) {
    if (auto* row = safeSpeak.data()) row->setChecked(on);
  });

  auto* cursorGroup = makeGroup(root, QStringLiteral("Text Cursor"));
  cursorGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Cursor Blinking"))
          .subtitle(QStringLiteral("Blink the text insertion cursor inside editable fields"))
          .icon(IconId::Type, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(a11ySet.cursorBlink, ctx.pageScope))
          .get());

  cursorGroup->addRow(
      lerp::kit::ui::EntryRow(QStringLiteral("Test Entry"))
          .placeholder(QStringLiteral("Type here to test cursor and typing settings"))
          .get());

  auto* assistGroup = makeGroup(root, QStringLiteral("Typing Assist"));
  assistGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Sticky Keys"))
          .subtitle(QStringLiteral("Press modifier keys one at a time instead of holding them together"))
          .bindChecked(SettingsCore::bind(a11ySet.stickyKeys, ctx.pageScope))
          .get());
  assistGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Slow Keys"))
          .subtitle(QStringLiteral("Require keys to be held briefly before registering a press"))
          .bindChecked(SettingsCore::bind(a11ySet.slowKeys, ctx.pageScope))
          .get());
  assistGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Bounce Keys"))
          .subtitle(QStringLiteral("Ignore rapid accidental duplicate presses of the same key"))
          .bindChecked(SettingsCore::bind(a11ySet.bounceKeys, ctx.pageScope))
          .get());

  auto nav = ctx.navigate;
  addNavRow(assistGroup, QStringLiteral("Key Repeat Settings"),
            QStringLiteral("Repeat rate, delay until repeat, and input layouts"),
            {}, IconId::Keyboard, [nav]() {
              if (nav) nav(QStringLiteral("keyboard"), {});
            });
}

void buildA11yPointingPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& s = be->settings();

  auto* pointerGroup = makeGroup(root, QStringLiteral("Pointer Behavior"));
  pointerGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Activate Windows on Hover"))
          .subtitle(QStringLiteral("Focus windows automatically when the pointer moves over them"))
          .icon(IconId::Mouse, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.input().followMouse, ctx.pageScope))
          .get());
  pointerGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Locate Pointer"))
          .subtitle(QStringLiteral("Highlight pointer location when Left Ctrl is pressed"))
          .icon(IconId::Location, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.accessibility().locatePointer, ctx.pageScope))
          .get());

  auto* relatedGroup = makeGroup(root, QStringLiteral("Related"));
  auto nav = ctx.navigate;
  addNavRow(relatedGroup, QStringLiteral("Mouse Settings"),
            QStringLiteral("Tracking speed, acceleration profile, and primary button layout"),
            {}, IconId::Mouse, [nav]() {
              if (nav) nav(QStringLiteral("mouse"), {});
            });
  addNavRow(relatedGroup, QStringLiteral("Trackpad Settings"),
            QStringLiteral("Tap to click, natural scrolling, and multi-finger gestures"),
            {}, IconId::Trackpad, [nav]() {
              if (nav) nav(QStringLiteral("trackpad"), {});
            });
}

void buildA11yZoomPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* a11y = be->a11y();
  auto& a11ySet = be->settings().accessibility();

  QPointer<SettingsBackend> safeBe(be);
  QPointer<A11yBridge> safeA11y(a11y);

  auto* magGroup = makeGroup(root, QStringLiteral("Magnifier"));
  auto* zoomRow = addNativeSliderRow(
      magGroup, QStringLiteral("Magnification Level"),
      QStringLiteral("Scale the desktop view smoothly around the pointer"),
      1.0, 4.0, 0.25, 1.0, QStringLiteral("×"), 2,
      [safeBe](double v) {
        if (auto* b = safeBe.data()) b->setA11yZoomAsync(v);
      },
      IconId::ZoomIn);

  QPointer<SliderRow> safeZoom(zoomRow);
  addActionRow(
      magGroup, QStringLiteral("Reset Zoom"),
      QStringLiteral("Restore normal desktop magnification immediately"),
      makeActionButton(
          QStringLiteral("Reset to 1.0×"), ButtonVariant::Utility,
          [safeBe, safeZoom]() {
            if (auto* row = safeZoom.data()) row->setValue(1.0);
            if (auto* b = safeBe.data()) b->setA11yZoomAsync(1.0);
          },
          Tokens::ControlSize::Sm),
      IconId::RotateCcw);

  auto* ctrlGroup = makeGroup(root, QStringLiteral("Zoom Controls"));
  const std::vector<QString> modKeys = {
      QStringLiteral("CTRL"),
      QStringLiteral("ALT"),
      QStringLiteral("SUPER"),
      QStringLiteral("SHIFT"),
  };

  auto syncZoomBinds = [safeA11y](bool kbd, bool scroll, const QString& mod) {
    if (auto* bridge = safeA11y.data()) bridge->setZoomBinds(kbd, scroll, mod);
  };

  auto* kbdRow = addSwitchRow(
      ctrlGroup, QStringLiteral("Keyboard Zoom Shortcuts"),
      QStringLiteral("Alt+Super+8 to toggle, Alt+Super+=/- to zoom"),
      a11ySet.zoomKbd.get(),
      [safeBe, syncZoomBinds](bool on) {
        auto* b = safeBe.data();
        if (!b) return;
        auto& acc = b->settings().accessibility();
        acc.zoomKbd.set(on);
        syncZoomBinds(on, acc.zoomScroll.get(), acc.zoomMod.get());
      },
      IconId::Keyboard);

  const bool initialScroll = a11ySet.zoomScroll.get();
  auto* scrollRow = addSwitchRow(
      ctrlGroup, QStringLiteral("Scroll Wheel Zoom"),
      QStringLiteral("Hold modifier and scroll to zoom desktop"), initialScroll, nullptr,
      IconId::Mouse);

  const int initialModIdx = indexForValue(modKeys, a11ySet.zoomMod.get(), 0);
  auto* modRow = addComboRow(
      ctrlGroup, QStringLiteral("Zoom Modifier Key"),
      QStringLiteral("Modifier held while scrolling to zoom in or out"),
      modKeys, initialModIdx,
      [safeBe, syncZoomBinds, modKeys](int i) {
        auto* b = safeBe.data();
        if (!b || i < 0 || i >= static_cast<int>(modKeys.size())) return;
        const QString mod = modKeys[static_cast<std::size_t>(i)];
        auto& acc = b->settings().accessibility();
        acc.zoomMod.set(mod);
        syncZoomBinds(acc.zoomKbd.get(), acc.zoomScroll.get(), mod);
      });
  modRow->setEnabled(initialScroll);

  QPointer<ComboRow> safeMod(modRow);
  scrollRow->setOnToggled([safeBe, syncZoomBinds](bool on) {
    auto* b = safeBe.data();
    if (!b) return;
    auto& acc = b->settings().accessibility();
    acc.zoomScroll.set(on);
    syncZoomBinds(acc.zoomKbd.get(), on, acc.zoomMod.get());
  });

  auto* rigidRow = addSwitchRow(
      ctrlGroup, QStringLiteral("Rigid Cursor Tracking"),
      QStringLiteral("Keep viewport locked around the pointer"),
      a11ySet.zoomRigid.get(),
      [safeBe, safeA11y](bool on) {
        if (auto* b = safeBe.data()) b->settings().accessibility().zoomRigid.set(on);
        if (auto* bridge = safeA11y.data()) bridge->setZoomRigid(on);
      });

  QPointer<SwitchRow> safeKbd(kbdRow);
  QPointer<SwitchRow> safeScroll(scrollRow);
  QPointer<SwitchRow> safeRigid(rigidRow);

  a11ySet.zoomKbd.observe(ctx.pageScope, [safeKbd](bool on) {
    if (auto* row = safeKbd.data()) row->setChecked(on);
  });
  a11ySet.zoomScroll.observe(ctx.pageScope, [safeScroll, safeMod](bool on) {
    if (auto* row = safeScroll.data()) row->setChecked(on);
    if (auto* row = safeMod.data()) row->setEnabled(on);
  });
  a11ySet.zoomMod.observe(ctx.pageScope, [safeMod, modKeys](const QString& mod) {
    if (auto* row = safeMod.data()) row->setSelectedIndex(indexForValue(modKeys, mod, 0));
  });
  a11ySet.zoomRigid.observe(ctx.pageScope, [safeRigid](bool on) {
    if (auto* row = safeRigid.data()) row->setChecked(on);
  });

  QObject::connect(a11y, &A11yBridge::hyprStatusReady, ctx.pageScope,
                   [safeZoom](const QVariantMap& st) {
                     auto* row = safeZoom.data();
                     if (!row || !st.contains(QStringLiteral("zoom"))) return;
                     const double z = std::clamp(st.value(QStringLiteral("zoom"), 1.0).toDouble(), 1.0, 4.0);
                     row->setValue(z);
                   });
  a11y->refreshHyprStatus();
}

} // namespace lerp::settings
