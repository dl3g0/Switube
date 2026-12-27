#include "platform_controls.hpp"
// Switube — Native YouTube Music client for Nintendo Switch.

#include <borealis.hpp>

#ifdef __SWITCH__
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "NXConsoleLog.h"
#include <array>
#include <cmath>
#include <curl/curl.h>
#include "yt_engine.hpp"
#include "download_manager.hpp"
#include "tabs.hpp"
#include "mini_player.hpp"
#include "playback_shortcuts.hpp"
#include "ui_helpers.hpp"
#include "i18n.hpp"
#include "screen_off.hpp"
#include "thread_helper.hpp"
#include "update.hpp"

namespace {

class SwitubeBrandHeader : public brls::Box {
 public:
  SwitubeBrandHeader() {
    setAxis(brls::Axis::ROW);
    setAlignItems(brls::AlignItems::CENTER);
    setHeight(52);
    setMarginTop(4);
    setMarginBottom(16);
    setPadding(0, 6, 0, 6);
    setFocusable(false);

    auto* logoMark = new LogoMark();
    addView(logoMark);

    auto* wordmark = swui::makeLabel("Switube", 25, nvgRGB(246, 245, 250), true);
    wordmark->setMarginLeft(11);
    addView(wordmark);
  }

 private:
  class LogoMark : public brls::View {
   public:
    LogoMark() {
      setDimensions(32, 32);
      setFocusable(false);
    }
    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style, brls::FrameContext*) override {
      const float cx = x + width * 0.5f;
      const float cy = y + height * 0.5f;
      const float r = std::min(width, height) * 0.48f;

      nvgSave(vg);
      // Círculo rojo estilo YouTube Music (#FF0033)
      nvgBeginPath(vg);
      nvgCircle(vg, cx, cy, r);
      nvgFillColor(vg, nvgRGB(255, 0, 51));
      nvgFill(vg);

      // Anillo blanco interior
      nvgBeginPath(vg);
      nvgCircle(vg, cx, cy, r * 0.60f);
      nvgStrokeWidth(vg, 1.8f);
      nvgStrokeColor(vg, nvgRGB(255, 255, 255));
      nvgStroke(vg);

      // Triángulo play blanco centrado
      const float pr = r * 0.34f;
      const float nx = pr * 0.18f;
      nvgBeginPath(vg);
      nvgMoveTo(vg, cx - pr * 0.65f + nx, cy - pr * 0.92f);
      nvgLineTo(vg, cx + pr * 1.05f + nx, cy);
      nvgLineTo(vg, cx - pr * 0.65f + nx, cy + pr * 0.92f);
      nvgClosePath(vg);
      nvgFillColor(vg, nvgRGB(255, 255, 255));
      nvgFill(vg);
      nvgRestore(vg);
    }
  };
};

class SidebarNavIcon : public brls::View {
 public:
  enum class Kind { Home, Search, Library, Downloads, NowPlaying, Settings };

  explicit SidebarNavIcon(Kind kind) : kind_(kind) {
    setDimensions(20, 20);
    setMarginRight(12);
    setFocusable(false);
  }

  void setActive(bool active) { active_ = active; }

  void draw(NVGcontext* vg, float x, float y, float width, float height,
            brls::Style, brls::FrameContext*) override {
    const float cx = x + width * 0.5f;
    const float cy = y + height * 0.5f;
    const NVGcolor col = active_ ? nvgRGB(246, 245, 250) : nvgRGB(172, 168, 180);

    nvgSave(vg);
    nvgStrokeColor(vg, col);
    nvgFillColor(vg, col);
    nvgStrokeWidth(vg, 1.8f);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);

    switch (kind_) {
      case Kind::Home: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, x + 2.5f, cy - 0.5f);
        nvgLineTo(vg, cx, y + 2.2f);
        nvgLineTo(vg, x + width - 2.5f, cy - 0.5f);
        nvgStroke(vg);

        nvgBeginPath(vg);
        nvgMoveTo(vg, x + 4.5f, cy - 0.5f);
        nvgLineTo(vg, x + 4.5f, y + height - 2.8f);
        nvgLineTo(vg, x + width - 4.5f, y + height - 2.8f);
        nvgLineTo(vg, x + width - 4.5f, cy - 0.5f);
        nvgStroke(vg);

        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx - 2.2f, y + height - 7.8f, 4.4f, 5.0f, 1.0f);
        nvgStroke(vg);
        break;
      }
      case Kind::Search: {
        nvgBeginPath(vg);
        nvgCircle(vg, cx - 1.5f, cy - 1.5f, 5.8f);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx + 2.7f, cy + 2.7f);
        nvgLineTo(vg, x + width - 2.6f, y + height - 2.6f);
        nvgStroke(vg);
        break;
      }
      case Kind::Library: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, x + 4.0f, y + 3.2f);
        nvgLineTo(vg, x + 4.0f, y + height - 3.2f);
        nvgMoveTo(vg, x + 8.0f, y + 3.2f);
        nvgLineTo(vg, x + 8.0f, y + height - 3.2f);
        nvgMoveTo(vg, x + 12.0f, y + 3.2f);
        nvgLineTo(vg, x + 12.0f, y + height - 3.2f);
        nvgMoveTo(vg, x + 14.8f, y + 4.0f);
        nvgLineTo(vg, x + 17.2f, y + height - 3.2f);
        nvgStroke(vg);
        break;
      }
      case Kind::Downloads: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, y + 3.0f);
        nvgLineTo(vg, cx, y + 12.5f);
        nvgMoveTo(vg, cx - 4.0f, y + 8.8f);
        nvgLineTo(vg, cx, y + 12.8f);
        nvgLineTo(vg, cx + 4.0f, y + 8.8f);
        nvgMoveTo(vg, x + 3.2f, y + 14.2f);
        nvgLineTo(vg, x + 3.2f, y + height - 3.0f);
        nvgLineTo(vg, x + width - 3.2f, y + height - 3.0f);
        nvgLineTo(vg, x + width - 3.2f, y + 14.2f);
        nvgStroke(vg);
        break;
      }
      case Kind::NowPlaying: {
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 7.2f);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 2.2f);
        nvgFill(vg);
        break;
      }
      case Kind::Settings: {
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 4.6f);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 1.9f);
        nvgFill(vg);
        for (int i = 0; i < 8; ++i) {
          float ang = static_cast<float>(i) * 0.785398f;
          nvgBeginPath(vg);
          nvgMoveTo(vg, cx + std::cos(ang) * 5.6f, cy + std::sin(ang) * 5.6f);
          nvgLineTo(vg, cx + std::cos(ang) * 7.8f, cy + std::sin(ang) * 7.8f);
          nvgStroke(vg);
        }
        break;
      }
    }
    nvgRestore(vg);
  }

 private:
  Kind kind_;
  bool active_ = false;
};

}  // namespace

class MainActivity : public brls::Activity {
 public:
  MainActivity() : alive(std::make_shared<std::atomic_bool>(true)) {}
  ~MainActivity() {
    alive->store(false);
    switube::I18n::getInstance().removeObserver(i18nObserverId);
  }

  CONTENT_FROM_XML_RES("activity/main.xml");

  BRLS_BIND(brls::TabFrame, tabFrame, "tabFrame");

  void onContentAvailable() override {
    registerPlaybackShortcuts(this);
    setupSidebarDesign();
    updateSidebarLabels();

    if (auto* frame = getContentView()) {
      frame->setBackgroundColor(nvgRGB(12, 10, 14));
      if (auto* footer = frame->getView("brls/applet_frame/footer")) {
        footer->setBackgroundColor(nvgRGB(10, 10, 14));
      }
    }
    if (tabFrame) {
      if (auto* sidebar = dynamic_cast<brls::Sidebar*>(tabFrame->getView("brls/tab_frame/sidebar"))) {
        sidebar->setBackgroundColor(nvgRGBA(14, 12, 18, 225));
        sidebar->setCornerRadius(0);
        sidebar->setMargins(0, 0, 0, 0);
        sidebar->setBorderThickness(0.0f);
      }
    }

    auto token = alive;
    i18nObserverId = switube::I18n::getInstance().addObserver([this, token]() {
      brls::sync([this, token]() {
        if (token->load()) {
          updateSidebarLabels();
        }
      });
    });
  }

  void setupSidebarDesign() {
    if (!tabFrame) return;
    auto* sidebar = dynamic_cast<brls::Sidebar*>(tabFrame->getView("brls/tab_frame/sidebar"));
    if (!sidebar) return;

    // Header con logo estilo YouTube Music + "Switube" (y ocultar headerLabel duplicado de Borealis)
    if (auto* firstItem = sidebar->getItem(0)) {
      if (auto* itemsBox = firstItem->getParent()) {
        if (auto* contentBox = dynamic_cast<brls::Box*>(itemsBox->getParent())) {
          for (auto* child : contentBox->getChildren()) {
            if (auto* lbl = dynamic_cast<brls::Label*>(child)) {
              lbl->setVisibility(brls::Visibility::GONE);
            }
          }
          contentBox->addView(new SwitubeBrandHeader(), 0);
        }
      }
    }

    // Agregar iconos estilo Aeri a cada item del sidebar
    const std::array<SidebarNavIcon::Kind, 6> kinds = {
        SidebarNavIcon::Kind::Home,
        SidebarNavIcon::Kind::Search,
        SidebarNavIcon::Kind::Library,
        SidebarNavIcon::Kind::Downloads,
        SidebarNavIcon::Kind::NowPlaying,
        SidebarNavIcon::Kind::Settings,
    };
    for (int i = 0; i < 6; ++i) {
      if (auto* it = sidebar->getItem(i)) {
        navItems[i] = it;
        auto* icon = new SidebarNavIcon(kinds[i]);
        navIcons[i] = icon;
        it->setAlignItems(brls::AlignItems::CENTER);
        if (auto* accent = it->getView("brls/sidebar/item_accent")) {
          accent->setHeight(24);
        }
        it->addView(icon, 1);
        it->getActiveEvent()->subscribe([this, i](brls::View*) {
          for (int k = 0; k < 6; ++k) {
            if (navIcons[k]) navIcons[k]->setActive(k == i);
          }
        });
        if (i == 0) icon->setActive(true);
      }
    }

    // Empujar "Ajustes" hacia la parte inferior con un separador sutil (estilo Aeri)
    if (auto* settingsItem = sidebar->getItem(5)) {
      if (auto* itemsBox = dynamic_cast<brls::Box*>(settingsItem->getParent())) {
        size_t idx = 5;
        auto& children = itemsBox->getChildren();
        for (size_t c = 0; c < children.size(); ++c) {
          if (children[c] == settingsItem) {
            idx = c;
            break;
          }
        }
        auto* spacer = new brls::Box();
        spacer->setHeight(152);
        spacer->setFocusable(false);
        itemsBox->addView(spacer, idx);

        auto* divider = new brls::Rectangle();
        divider->setHeight(1);
        divider->setColor(nvgRGBA(255, 255, 255, 22));
        divider->setMarginLeft(10);
        divider->setMarginRight(10);
        divider->setMarginBottom(8);
        divider->setFocusable(false);
        itemsBox->addView(divider, idx + 1);
      }
    }
  }

  void updateSidebarLabels() {
    if (navItems[0]) navItems[0]->setLabel(switube::tr("tab.home"));
    if (navItems[1]) navItems[1]->setLabel(switube::tr("tab.search"));
    if (navItems[2]) navItems[2]->setLabel(switube::tr("tab.library"));
    if (navItems[3]) navItems[3]->setLabel(switube::tr("tab.downloads"));
    if (navItems[4]) navItems[4]->setLabel(switube::tr("tab.now_playing"));
    if (navItems[5]) navItems[5]->setLabel(switube::tr("tab.settings"));
  }

 private:
  std::shared_ptr<std::atomic_bool> alive;
  std::array<brls::SidebarItem*, 6> navItems{};
  std::array<SidebarNavIcon*, 6> navIcons{};
  size_t i18nObserverId = 0;
};

int main(int argc, char* argv[]) {
  brls::Logger::setLogLevel(brls::LogLevel::LOG_DEBUG);

#ifdef __SWITCH__
  mkdir("/config", 0755);
  mkdir("/config/Switube", 0755);
  nxlog::setLogFile("/config/Switube/app.log");
  nxlog::push("Switube " APP_VERSION " starting...");
  brls::FontLoader::USER_EMOJI_PATH = "romfs:/fonts/OpenMoji.ttf";
#endif

  curl_global_init(CURL_GLOBAL_ALL);
  switube::update::init(argc, argv);

  // Cargar configuración de idioma antes de iniciar Borealis
  switube::I18n::getInstance().init();
  brls::Platform::APP_LOCALE_DEFAULT = (switube::I18n::getInstance().getLanguage() == switube::Language::Spanish)
      ? brls::LOCALE_ES
      : brls::LOCALE_EN_US;

  nxlog::push("Initializing Borealis...");
  if (!brls::Application::init()) {
    nxlog::push("Failed to initialize Borealis!");
    return EXIT_FAILURE;
  }

  nxlog::push("Creating window...");
  brls::Application::createWindow("Switube");

  // Mantener la pantalla encendida (permite atenuar brillo por inactividad pero nunca apaga la pantalla)
  swplatform::preventSleep(true);
  brls::Application::getPlatform()->setThemeVariant(brls::ThemeVariant::DARK);
  brls::Application::setGlobalQuit(false);

  // Tema unificado estilo ytm-rs (pizarra profunda + carmesí YouTube Music + pills limpios)
  auto theme = brls::Application::getTheme();
  theme.addColor("brls/background", nvgRGB(12, 10, 14));
  theme.addColor("brls/accent", nvgRGB(255, 48, 72));
  // Borealis ignores alpha on brls/highlight/background (uses highlightAlpha),
  // so keep this an opaque dark slate RGB pill so white text stays crisp.
  theme.addColor("brls/highlight/background", nvgRGB(40, 36, 48));
  theme.addColor("brls/highlight/color1", nvgRGB(255, 48, 72));
  theme.addColor("brls/highlight/color2", nvgRGB(255, 92, 112));
  theme.addColor("brls/applet_frame/separator", nvgRGBA(255, 255, 255, 14));
  theme.addColor("brls/sidebar/background", nvgRGBA(14, 12, 18, 225));
  theme.addColor("brls/sidebar/active_item", nvgRGB(242, 240, 245));
  theme.addColor("brls/sidebar/separator", nvgRGBA(255, 255, 255, 14));
  theme.addColor("brls/dialog/backdrop", nvgRGBA(6, 5, 10, 195));

  auto style = brls::Application::getStyle();
  style.addMetric("brls/highlight/stroke_width", 2.0f);
  style.addMetric("brls/highlight/shadow_width", 0.0f);
  style.addMetric("brls/highlight/shadow_opacity", 64.0f);
  style.addMetric("brls/tab_frame/sidebar_width", 274.0f);
  style.addMetric("brls/sidebar/padding_left", 18.0f);
  style.addMetric("brls/sidebar/padding_right", 14.0f);
  style.addMetric("brls/sidebar/padding_bottom", 8.0f);
  style.addMetric("brls/sidebar/item_height", 48.0f);

  nxlog::push("Registering XML views...");
  brls::Application::registerXMLView("GradientBox", swui::GradientBox::create);
  brls::Application::registerXMLView("HomeTab", HomeTab::create);
  brls::Application::registerXMLView("SearchTab", SearchTab::create);
  brls::Application::registerXMLView("LibraryTab", LibraryTab::create);
  brls::Application::registerXMLView("DownloadsTab", DownloadsTab::create);
  brls::Application::registerXMLView("NowPlayingTab", NowPlayingTab::create);
  brls::Application::registerXMLView("SettingsTab", SettingsTab::create);
  brls::Application::registerXMLView("MiniPlayer", MiniPlayer::create);

  nxlog::push("Initializing YtEngine...");
  switube::YtEngine::getInstance().init();
  nxlog::push("Initializing DownloadManager...");
  switube::DownloadManager::getInstance().init();
  switube::ScreenOffManager::getInstance().init();

  nxlog::push("Pushing MainActivity...");
  auto* activity = new MainActivity();
  brls::Application::pushActivity(activity);

  // Comprobación silenciosa de actualizaciones al iniciar
  switube::update::checkAsync([](switube::update::Release r) {
    if (r.ok && r.installable()) {
      switube::update::promptInstall(r);
    }
  });

  bool inputSnapshotReady = false;
  bool prevButtons[brls::_BUTTON_MAX]{};
  float anchorAxes[brls::_AXES_MAX]{};

  nxlog::push("Entering mainLoop...");
  while (brls::Application::mainLoop()) {
    nxlog::drain();

    bool hadInput = false;
    const auto& cs = brls::Application::getControllerState();
    if (!inputSnapshotReady) {
      for (int i = 0; i < brls::_BUTTON_MAX; ++i) prevButtons[i] = cs.buttons[i];
      for (int i = 0; i < brls::_AXES_MAX; ++i) anchorAxes[i] = cs.axes[i];
      inputSnapshotReady = true;
    } else {
      for (int i = 0; i < brls::_BUTTON_MAX; ++i) {
        if (cs.buttons[i] != prevButtons[i]) {
          prevButtons[i] = cs.buttons[i];
          hadInput = true;
        }
      }
      for (int i = 0; i < brls::_AXES_MAX; ++i) {
        if (std::abs(cs.axes[i] - anchorAxes[i]) > 0.25f) {
          anchorAxes[i] = cs.axes[i];
          hadInput = true;
        }
      }
    }
#ifdef __SWITCH__
    if (!hadInput) {
      HidTouchScreenState touchState{};
      hidGetTouchScreenStates(&touchState, 1);
      if (touchState.count > 0) hadInput = true;
    }
#endif
    if (hadInput) {
      switube::ScreenOffManager::getInstance().notifyUserActivity();
    }
    switube::ScreenOffManager::getInstance().tickIdle();
  }

  nxlog::push("Exiting mainLoop...");
  switube::requestAppShutdown();
  switube::YtEngine::getInstance().shutdown();
  swui::shutdownRemoteImages();
  switube::waitForWorkers(2000);
  curl_global_cleanup();
  swplatform::shutdown();
  swplatform::preventSleep(false);
  switube::update::applyPending();

  nxlog::push("Switube terminated cleanly.");
  return EXIT_SUCCESS;
}
