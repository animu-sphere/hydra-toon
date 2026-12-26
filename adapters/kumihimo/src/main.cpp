// SPDX-License-Identifier: Apache-2.0
// The Kumihimo host of GPU handoff policy §9: a Win32 window whose swapchain
// image shows an avatar drawn through the GPU handoff and Kumihimo UI drawn
// through kumihimo::vulkan, in one render pass. The host lends its device to
// the renderer, binds each handed-off slot to Kumihimo as a premultiplied
// image, waits for the handoff's timeline value at the fragment stage, and
// releases the slot with its own timeline value. A readback mode draws the
// same frames from ColorProducts uploaded to a host image. --smoke checks the
// presented frames against the CPU composite of their capture under the
// validation layer; --measure writes both paths' timings as JSON.
// Built with a session of usd-avatar-runtime (toon-kumihimo-vrm, §14), it
// also plays a live avatar: the session evaluates from the host's elapsed
// time, and its results replace the scene's values before each extraction
// and again at the late read.
#include "avatar_runtime.hpp"
#include "camera.hpp"
#include "checkerboard.hpp"
#include "compare.hpp"
#include "lending_host.hpp"
#include "panel.hpp"
#include "hydra_scene.hpp"
#include "playback.hpp"
#include "telemetry.hpp"


#include <kumihimo/vulkan/renderer.hpp>

#include <toon/vulkan_handoff.hpp>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <shobjidl.h>

#include <vulkan/vulkan_win32.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>


namespace {

using toon_lending::Require;

constexpr int kSkip = 77;
// The renderer's own background is transparent, so its product is the
// foreground alone; the Inspector's background lies behind it: the pass's
// clear colour, or a checkerboard.

void Check(VkResult result, const char* operation) {
  if (result != VK_SUCCESS) {
    throw std::runtime_error(std::string(operation) + " failed: VkResult " +
                             std::to_string(result));
  }
}

void Check(const std::vector<kumihimo::Diagnostic>& diagnostics, const char* operation) {
  if (diagnostics.empty()) return;
  for (const auto& d : diagnostics) {
    std::cerr << d.code << " at '" << d.path << "': " << d.message << '\n';
  }
  throw std::runtime_error(operation);
}

struct Arguments {
  std::string shaders;
  std::string kumihimo_shaders;
  std::string stage;
  std::uint32_t samples = 4;
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  bool readback = false;
  std::string smoke;    // Output directory of a scripted smoke run.
  std::string measure;  // Output JSON of a scripted measurement run.
  std::uint32_t frames = 240;
  std::uint32_t warmup = 60;
  // A folder of .kumihimo views to compose instead of the embedded ones.
  std::string views;
  // Which Inspector sections start open.
  toon_kumihimo::Sections sections = toon_kumihimo::Sections::standard;
  // The live avatar's motion and options; without a motion the stage is
  // shown as it is.
  Toon::viewport::AvatarRuntimeOptions avatar;
};

Arguments Parse(int argc, char** argv) {
  Arguments arguments;
  for (int at = 1; at < argc; ++at) {
    const std::string argument = argv[at];
    const auto value = [&]() -> std::string {
      Require(at + 1 < argc, argument + " needs a value");
      return argv[++at];
    };
    const auto number = [&] { return static_cast<std::uint32_t>(std::stoul(value())); };
#if TOON_KUMIHIMO_HAS_AVATAR_RUNTIME && !TOON_KUMIHIMO_AVATAR_IS_MMD
    const auto on_off = [&] {
      const std::string chosen = value();
      Require(chosen == "on" || chosen == "off", argument + " is on or off");
      return chosen == "on";
    };
#endif
    if (argument == "--shaders") arguments.shaders = value();
    else if (argument == "--kumihimo-shaders") arguments.kumihimo_shaders = value();
    else if (argument == "--stage") arguments.stage = value();
    else if (argument == "--samples") arguments.samples = number();
    else if (argument == "--width") arguments.width = number();
    else if (argument == "--height") arguments.height = number();
    else if (argument == "--readback") arguments.readback = true;
    else if (argument == "--smoke") arguments.smoke = value();
    else if (argument == "--measure") arguments.measure = value();
    else if (argument == "--frames") arguments.frames = number();
    else if (argument == "--warmup") arguments.warmup = number();
    else if (argument == "--views") arguments.views = value();
    else if (argument == "--sections") {
      const std::string sections = value();
      Require(sections == "default" || sections == "closed" || sections == "open",
          "--sections is default, closed or open");
      arguments.sections = sections == "closed" ? toon_kumihimo::Sections::closed
                         : sections == "open"   ? toon_kumihimo::Sections::open
                                                : toon_kumihimo::Sections::standard;
    }
#if TOON_KUMIHIMO_HAS_AVATAR_RUNTIME
    else if (argument == "--avatar-motion") arguments.avatar.motion = value();
    else if (argument == "--play") arguments.avatar.play = true;
#if TOON_KUMIHIMO_AVATAR_IS_MMD
    else if (argument == "--avatar-model") arguments.avatar.model = value();
#else
    else if (argument == "--vrm-face") arguments.avatar.face = true;
    else if (argument == "--secondary-motion") arguments.avatar.secondary_motion = on_off();
    else if (argument == "--loop") arguments.avatar.loop = on_off();
#endif
#endif
    else Require(false, "unknown argument " + argument);
  }
  Require(!arguments.shaders.empty() && !arguments.kumihimo_shaders.empty() &&
              !arguments.stage.empty(),
      "usage: " TOON_KUMIHIMO_HOST_NAME " --shaders DIR --kumihimo-shaders DIR --stage FILE "
      "[--samples N] [--width W] [--height H] [--readback] "
      "[--views DIR] [--sections default|closed|open] [--smoke DIR | "
      "--measure FILE [--frames N] [--warmup N]]"
#if TOON_KUMIHIMO_AVATAR_IS_MMD
      " [--avatar-motion FILE [--play] [--avatar-model FILE]]"
#elif TOON_KUMIHIMO_HAS_AVATAR_RUNTIME
      " [--avatar-motion FILE [--play] [--loop on|off] [--secondary-motion on|off] [--vrm-face]]"
#endif
  );
  Require(!arguments.avatar.motion.empty() || (!arguments.avatar.play && !arguments.avatar.face && arguments.avatar.model.empty() &&
              arguments.avatar.secondary_motion && arguments.avatar.loop),
      "the live avatar's options need --avatar-motion");
  Require(arguments.smoke.empty() || arguments.measure.empty(),
      "--smoke and --measure are separate runs");
  Require(arguments.width > 0 && arguments.height > 0 && arguments.frames > 0,
      "the extent and --frames must be non-zero");
  return arguments;
}

std::vector<std::uint32_t> ReadSpirv(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  Require(file.good(), "cannot open " + path.string());
  const auto bytes = static_cast<std::size_t>(file.tellg());
  Require(bytes > 0 && bytes % 4 == 0, "malformed SPIR-V " + path.string());
  std::vector<std::uint32_t> words(bytes / 4);
  file.seekg(0);
  file.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(bytes));
  return words;
}

// Largest float logical length whose ceil(length * scale) equals the
// physical extent, as Kumihimo computes it.
float LogicalLength(std::uint32_t pixels, float scale) {
  float value = static_cast<float>(static_cast<double>(pixels) / scale);
  while (std::ceil(static_cast<double>(value) * scale) > pixels) {
    value = std::nextafter(value, 0.0F);
  }
  while (std::ceil(static_cast<double>(value) * scale) < pixels) {
    value = std::nextafter(value, std::numeric_limits<float>::infinity());
  }
  return value;
}

struct Series {
  std::vector<double> values;

  // Nearest rank.
  [[nodiscard]] double Percentile(double rank) const {
    if (values.empty()) return 0;
    std::vector<double> sorted = values;
    std::sort(sorted.begin(), sorted.end());
    const auto at = static_cast<std::size_t>(
        std::ceil(rank / 100.0 * static_cast<double>(sorted.size())));
    return sorted[std::clamp<std::size_t>(at, 1, sorted.size()) - 1];
  }
  void Write(std::ostream& out, const char* name) const {
    double sum = 0;
    double max = 0;
    for (const double value : values) {
      sum += value;
      max = std::max(max, value);
    }
    out << '"' << name << "\": {\"p50\": " << Percentile(50)
        << ", \"p95\": " << Percentile(95) << ", \"p99\": " << Percentile(99)
        << ", \"mean\": " << (values.empty() ? 0 : sum / values.size())
        << ", \"max\": " << max << '}';
  }
};

// The runtime's profile of a run's updates: how many it recorded and
// accepted, the largest presentation, and each stage that ran, nearest-rank
// milliseconds over the updates it ran in.
void WriteProfile(std::ostream& out, const kumihimo::ProfilingSnapshot& profile) {
  std::size_t accepted = 0;
  std::uint64_t nodes = 0;
  std::uint64_t layout_passes = 0;
  for (const auto& frame : profile.frames) {
    if (frame.outcome == kumihimo::FrameOutcome::accepted) ++accepted;
    nodes = std::max(nodes, frame.counter(kumihimo::WorkCounter::nodes).value_or(0));
    layout_passes += frame.counter(kumihimo::WorkCounter::layout_passes).value_or(0);
  }
  const auto ms = [](const std::optional<std::uint64_t>& value) {
    return value ? static_cast<double>(*value) / 1e6 : 0.0;
  };
  out << "\"ui_profile\": {\"updates\": " << profile.frames.size() << ", \"accepted\": " << accepted
      << ", \"nodes\": " << nodes << ", \"layout_passes\": " << layout_passes
      << ", \"total_ms\": {\"p50\": " << ms(profile.total.median) << ", \"p95\": " << ms(profile.total.p95)
      << "}, \"stages_ms\": {";
  bool first = true;
  for (std::size_t stage = 0; stage < kumihimo::cpu_stage_count; ++stage) {
    const auto& summary = profile.inclusive[stage];
    if (summary.available == 0) continue;
    out << (first ? "" : ", ") << '"' << kumihimo::to_string(kumihimo::CpuStage(stage))
        << "\": {\"runs\": " << summary.available << ", \"p50\": " << ms(summary.median)
        << ", \"p95\": " << ms(summary.p95) << '}';
    first = false;
  }
  out << "}}";
}

std::string Escape(const std::string& text) {
  std::string escaped;
  for (const char c : text) {
    if (c == '"' || c == '\\') escaped += '\\';
    escaped += c;
  }
  return escaped;
}

double Milliseconds(std::int64_t from, std::int64_t to) {
  return static_cast<double>(to - from) * 1e-6;
}

class App;
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

// A host-owned image the readback path uploads each frame's product into.
struct Upload {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint64_t handle = 0;
  bool initialized = false;
};

// A page of the frame's glyph atlas: white RGB with coverage in alpha,
// rewritten each frame once WaitFrame has retired the last one that drew it.
struct AtlasPage {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  std::uint32_t size = 0;
  bool initialized = false;
};

// Atlas page handles, far from the slots' and the upload's.
constexpr std::uint64_t kAtlasHandles = 1ULL << 32;

// A captured swapchain image, read back for the smoke.
struct Readback {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  VkDeviceSize size = 0;
};

class App {
public:
  explicit App(const Arguments& arguments)
      : arguments_(arguments), panel_(arguments.samples, arguments.views, arguments.sections) {
    handoff_ = !arguments.readback;
    samples_ = arguments.samples;
  }

  // Separate from construction, so the destructor also cleans up after a
  // setup that failed half way.
  void Initialize() {
    CreateWindowAndDevice();
    const std::string error = LoadScene(arguments_.stage);
    Require(error.empty(), error);
    CreateRenderers();
  }

  ~App() {
    if (window_) SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
    if (host_ == nullptr) {
      if (window_) DestroyWindow(window_);
      return;
    }
    vkDeviceWaitIdle(device_);
    if (kumihimo_) {
      kumihimo_->retire(kumihimo_frame_);
      for (const auto& [key, handle] : slot_handles_) {
        (void)kumihimo_->unbind_image({handle.handle});
        if (handle.previews != 0) (void)kumihimo_->unbind_image({handle.previews});
      }
      if (upload_.handle != 0) (void)kumihimo_->unbind_image({upload_.handle});
      for (std::size_t page = 0; page < atlas_.size(); ++page)
        (void)kumihimo_->unbind_image({kAtlasHandles + page});
      kumihimo_.reset();
    }
    // The handoff renderer's teardown waits for release values not yet
    // reached, so it goes before the host's timeline semaphore.
    renderer_.reset();
    DestroyUpload();
    DestroyAtlas();
    DestroyReadback();
    DestroySwapchain();
    checkerboard_.reset();
    if (pass_) vkDestroyRenderPass(device_, pass_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    if (atlas_sampler_) vkDestroySampler(device_, atlas_sampler_, nullptr);
    for (const VkSemaphore semaphore : finished_) vkDestroySemaphore(device_, semaphore, nullptr);
    if (acquired_) vkDestroySemaphore(device_, acquired_, nullptr);
    if (timeline_) vkDestroySemaphore(device_, timeline_, nullptr);
    if (fence_) vkDestroyFence(device_, fence_, nullptr);
    if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
    // The session goes before the scene it is bound to.
    avatar_.reset();
    scene_.reset();
    if (surface_) vkDestroySurfaceKHR(host_->instance(), surface_, nullptr);
    host_.reset();
    if (window_) DestroyWindow(window_);
  }
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  int Run() {
    const int result = !arguments_.smoke.empty() ? avatar_ ? LiveSmoke() : Smoke()
                     : !arguments_.measure.empty() ? Measure()
                                                   : Interactive();
    if (avatar_) std::cout << avatar_->Report();
    return result;
  }

  int Interactive() {
    ShowWindow(window_, SW_SHOW);
    while (!closed_) {
      if (!Pump()) break;
      // The dialog runs its own message loop, so it is shown here rather
      // than inside the input that asked for it.
      if (std::exchange(choose_stage_, false)) {
        if (auto path = ChooseStage()) open_path_ = std::move(path);
        RestartClock();
      }
      // Time spent in the dialog or minimized is not played.
      if (minimized_) RestartClock();
      else Frame();
    }
    return 0;
  }

  LRESULT Message(UINT message, WPARAM wparam, LPARAM lparam) try {
    const auto point = [&] {
      return kumihimo::Point{(static_cast<float>(GET_X_LPARAM(lparam)) + 0.5F) / scale_,
          (static_cast<float>(GET_Y_LPARAM(lparam)) + 0.5F) / scale_};
    };
    switch (message) {
    case WM_CLOSE:
      closed_ = true;
      return 0;
    case WM_SIZE:
      minimized_ = wparam == SIZE_MINIMIZED || LOWORD(lparam) == 0 || HIWORD(lparam) == 0;
      resized_ = true;
      return 0;
    case WM_EXITSIZEMOVE:
      // Dragging the frame stops the loop; that time is not played either.
      RestartClock();
      return 0;
    case WM_DPICHANGED: {
      const auto* suggested = reinterpret_cast<const RECT*>(lparam);
      SetWindowPos(window_, nullptr, suggested->left, suggested->top,
          suggested->right - suggested->left, suggested->bottom - suggested->top,
          SWP_NOZORDER | SWP_NOACTIVATE);
      resized_ = true;
      return 0;
    }
    case WM_CHAR:
      Character(static_cast<wchar_t>(wparam));
      return 0;
    case WM_KEYDOWN:
      if (wparam == 'O' && GetKeyState(VK_CONTROL) < 0) {
        if ((lparam & (1LL << 30)) == 0) choose_stage_ = true;
      } else if (panel_.editing() && wparam != VK_TAB && EditingKey(wparam, lparam)) {
        // A focused text field takes its editing keys; its characters
        // arrive as WM_CHAR.
      } else if (panel_.editing() && wparam != VK_TAB && wparam != VK_ESCAPE) {
        // Other keys, such as Space and F, type into the field.
      } else if (wparam == VK_SPACE && (lparam & (1LL << 30)) == 0)
        handoff_ = !handoff_;
      else if (Shortcut(wparam, (lparam & (1LL << 30)) != 0)) {
        // One of the native viewport's keys.
      }
      else if (wparam == VK_ESCAPE) {
        if (panel_.resizing() || panel_.scrolling()) {
          DispatchUi(kumihimo::PointerCancel{{1}});
          ReleaseCapture();
        } else
          closed_ = true;
      } else if (wparam == VK_TAB) {
        if (GetKeyState(VK_SHIFT) < 0)
          DispatchUi(kumihimo::FocusPrevious{});
        else
          DispatchUi(kumihimo::FocusNext{});
      } else if (wparam == VK_RETURN && (lparam & (1LL << 30)) == 0) {
        DispatchUi(kumihimo::Activate{});
      } else if (wparam == VK_LEFT)
        DispatchUi(kumihimo::Navigate{kumihimo::Direction::left});
      else if (wparam == VK_RIGHT)
        DispatchUi(kumihimo::Navigate{kumihimo::Direction::right});
      else if (wparam == VK_UP)
        DispatchUi(kumihimo::Navigate{kumihimo::Direction::up});
      else if (wparam == VK_DOWN)
        DispatchUi(kumihimo::Navigate{kumihimo::Direction::down});
      else if (wparam == VK_HOME)
        DispatchUi(kumihimo::KeyDown{kumihimo::Key::home});
      else if (wparam == VK_END)
        DispatchUi(kumihimo::KeyDown{kumihimo::Key::end});
      return 0;
    case WM_LBUTTONDOWN: {
      if (drag_.active()) return 0;
      // The UI sees a press in the scene too, which takes the focus off a
      // text field; the drag that follows is the camera's.
      const bool scene = panel_.IsScenePoint(point());
      DispatchUi(kumihimo::PointerDown{{1}, point()});
      if (scene)
        drag_.Press(Toon::viewport::PointerButton::Left, (wparam & MK_SHIFT) != 0,
            GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
      SetCapture(window_);
      return 0;
    }
    case WM_LBUTTONUP: {
      if (!drag_.Release(Toon::viewport::PointerButton::Left) && drag_.active()) return 0;
      DispatchUi(kumihimo::PointerUp{{1}, point()}, true);
      if (GetCapture() == window_)
        ReleaseCapture();
      return 0;
    }
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
      // Not while another press is held, on the UI or in the scene.
      if (GetCapture() == window_ || !panel_.IsScenePoint(point())) return 0;
      if (drag_.Press(message == WM_MBUTTONDOWN ? Toon::viewport::PointerButton::Middle
                                                : Toon::viewport::PointerButton::Right,
              false, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)))
        SetCapture(window_);
      return 0;
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
      if (drag_.Release(message == WM_MBUTTONUP ? Toon::viewport::PointerButton::Middle
                                                : Toon::viewport::PointerButton::Right) &&
          GetCapture() == window_)
        ReleaseCapture();
      return 0;
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE, window_, 0};
      TrackMouseEvent(&track);
    }
      if (drag_.active() && camera_)
        drag_.Move(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam),
            static_cast<float>(scene_pixels_.y1 - scene_pixels_.y0), *camera_);
      else
        DispatchUi(kumihimo::PointerMove{{1}, point()});
      return 0;
    case WM_MOUSELEAVE:
      if (GetCapture() != window_)
        DispatchUi(kumihimo::PointerCancel{{1}});
      return 0;
    case WM_MOUSEWHEEL: {
      POINT client{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(window_, &client);
      const kumihimo::Point position{(static_cast<float>(client.x) + 0.5F) / scale_,
          (static_cast<float>(client.y) + 0.5F) / scale_};
      const float steps = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA;
      if (camera_ && panel_.IsScenePoint(position))
        camera_->Dolly(steps);
      else
        DispatchUi(kumihimo::Scroll{position, {0, -steps * 40.0F}});
      return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_KILLFOCUS:
      drag_.Cancel();
      DispatchUi(kumihimo::PointerCancel{{1}});
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lparam) == HTCLIENT) {
        POINT client{};
        GetCursorPos(&client);
        ScreenToClient(window_, &client);
        const kumihimo::Point position{static_cast<float>(client.x) / scale_,
            static_cast<float>(client.y) / scale_};
        const bool resize = panel_.resizing() || panel_.HitsSplitter(position);
        SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(resize ? 32644 : 32512)));
        return TRUE;
      }
      break;
    default:
      break;
    }
    return DefWindowProcW(window_, message, wparam, lparam);
  } catch (const std::exception&) {
    input_error_ = std::current_exception();
    closed_ = true;
    return 0;
  }

private:
  // A character typed into the focused text field, from UTF-16 units; the
  // Windows IME's default window commits through here too.
  void Character(wchar_t unit) {
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      high_surrogate_ = unit;
      return;
    }
    wchar_t text[2]{unit, 0};
    int count = 1;
    if (unit >= 0xDC00 && unit <= 0xDFFF) {
      if (high_surrogate_ == 0) return;
      text[0] = high_surrogate_;
      text[1] = unit;
      count = 2;
    }
    high_surrogate_ = 0;
    if (unit < 0x20 || unit == 0x7F || !panel_.editing() || GetKeyState(VK_CONTROL) < 0) return;
    std::string utf8(8, '\0');
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, count, utf8.data(),
        static_cast<int>(utf8.size()), nullptr, nullptr);
    if (bytes <= 0) return;
    utf8.resize(static_cast<std::size_t>(bytes));
    DispatchUi(kumihimo::TextInput{std::move(utf8)});
  }

  // The native viewport's keys, outside a text field; false for the others.
  bool Shortcut(WPARAM key, bool repeated) {
    if (GetKeyState(VK_CONTROL) < 0) return false;
    switch (key) {
    case 'F':
      if (camera_) camera_->Frame(Toon::viewport::SceneBounds(snapshot_));
      return true;
    case 'R':
      if (camera_) camera_->Reset();
      return true;
    case 'O':
      if (repeated) return true;
      panel_.SetHidden(!panel_.hidden());
      // A press the hidden UI held; the camera's drag goes on.
      if (!drag_.active() && GetCapture() == window_) ReleaseCapture();
      return true;
    case 'P':
      if (!repeated) save_capture_ = true;
      return true;
    case '1':
    case '2':
    case '4':
    case '8':
      if (!repeated) panel_.SetSamples(static_cast<std::uint32_t>(key - '0'));
      return true;
    default:
      return false;
    }
  }

  // The scene as shown, without the UI and the bones, written where the host
  // runs, or beside the smoke's images; an earlier capture is never replaced.
  void SaveCapture(const Toon::ColorProduct& product, const Toon::CompositeBackground& background) {
    try {
      const std::filesystem::path directory =
          arguments_.smoke.empty() ? std::filesystem::current_path() : arguments_.smoke;
      std::filesystem::path file;
      for (std::uint32_t number = 1; file.empty() || std::filesystem::exists(file); ++number)
        file = directory / ("toon-kumihimo-" + std::to_string(number) + ".ppm");
      toon_kumihimo::WritePpm(file.string(), toon_kumihimo::Composite(product, background),
          product.width, product.height, false);
      captured_ = file;
      panel_state_.capture = "Captured " + file.filename().string();
      std::cout << "Captured " << product.width << 'x' << product.height << " to "
                << file.string() << std::endl;
    } catch (const std::exception& failure) {
      panel_state_.capture = std::string("Capture failed: ") + failure.what();
      std::cerr << panel_state_.capture << '\n';
    }
  }

  // The keys a focused text field edits with, as Kumihimo's Win32 starter
  // maps them; false for the others.
  bool EditingKey(WPARAM key, LPARAM flags) {
    const kumihimo::Modifiers modifiers{.shift = GetKeyState(VK_SHIFT) < 0,
        .control = GetKeyState(VK_CONTROL) < 0};
    std::optional<kumihimo::Key> mapped;
    switch (key) {
    case VK_LEFT: mapped = kumihimo::Key::left; break;
    case VK_RIGHT: mapped = kumihimo::Key::right; break;
    case VK_UP: mapped = kumihimo::Key::up; break;
    case VK_DOWN: mapped = kumihimo::Key::down; break;
    case VK_HOME: mapped = kumihimo::Key::home; break;
    case VK_END: mapped = kumihimo::Key::end; break;
    case VK_BACK: mapped = kumihimo::Key::backspace; break;
    case VK_DELETE: mapped = kumihimo::Key::delete_key; break;
    case VK_ESCAPE: mapped = kumihimo::Key::escape; break;
    case VK_RETURN: mapped = kumihimo::Key::enter; break;
    case 'A': if (modifiers.control) mapped = kumihimo::Key::a; break;
    case 'C': if (modifiers.control) mapped = kumihimo::Key::c; break;
    case 'V': if (modifiers.control) mapped = kumihimo::Key::v; break;
    case 'X': if (modifiers.control) mapped = kumihimo::Key::x; break;
    case 'Z': if (modifiers.control) mapped = kumihimo::Key::z; break;
    default: break;
    }
    if (!mapped) return false;
    DispatchUi(kumihimo::KeyDown{*mapped, modifiers, (flags & (1LL << 30)) != 0});
    return true;
  }

  template <class T>
  void DispatchUi(T data, bool click = false) {
    const kumihimo::InputEvent event{std::chrono::microseconds(Toon::SteadyNanoseconds() / 1000),
        std::move(data)};
    for (const auto action : panel_.Dispatch(event)) {
      switch (action) {
      case toon_kumihimo::PanelAction::SwitchPath:
        handoff_ = !handoff_;
        if (click)
          ++switch_clicks_;
        break;
      case toon_kumihimo::PanelAction::ResetCamera:
        if (camera_)
          camera_->Reset();
        break;
      case toon_kumihimo::PanelAction::ZoomIn:
        if (camera_)
          camera_->Dolly(1);
        break;
      case toon_kumihimo::PanelAction::ZoomOut:
        if (camera_)
          camera_->Dolly(-1);
        break;
      // The transport, as the native viewport's Animation section drives it:
      // a seek or step pauses, and the clock restarts on every change.
      case toon_kumihimo::PanelAction::TogglePlayback:
        playback_.SetPlaying(!playback_.playing());
        break;
      case toon_kumihimo::PanelAction::SeekStart:
        playback_.Seek(playback_.start());
        break;
      case toon_kumihimo::PanelAction::StepBack:
        playback_.Step(-1);
        break;
      case toon_kumihimo::PanelAction::StepForward:
        playback_.Step(1);
        break;
      case toon_kumihimo::PanelAction::Seek:
        playback_.Seek(panel_.seek_time());
        break;
      case toon_kumihimo::PanelAction::OpenFile:
        choose_stage_ = true;
        break;
      case toon_kumihimo::PanelAction::ToggleAvatar:
        ControlAvatar(avatar_ && avatar_->status().playing ? Avatar::Action::Pause : Avatar::Action::Play);
        break;
      case toon_kumihimo::PanelAction::ResetAvatar:
        ControlAvatar(Avatar::Action::Reset);
        break;
      case toon_kumihimo::PanelAction::StopAvatar:
        ControlAvatar(Avatar::Action::Stop);
        break;
      }
      RestartClock();
    }
  }

  toon_kumihimo::PixelRect Pixels(kumihimo::Rect rect) const {
    const auto pixel = [&](float logical, std::uint32_t limit) {
      return static_cast<std::uint32_t>(std::clamp(
          std::round(static_cast<double>(logical) * scale_), 0.0, static_cast<double>(limit)));
    };
    return {pixel(rect.origin.x, extent_.width), pixel(rect.origin.y, extent_.height),
        pixel(rect.origin.x + rect.size.width, extent_.width),
        pixel(rect.origin.y + rect.size.height, extent_.height)};
  }

  struct SlotHandle {
    std::uint64_t handle = 0;
    std::uint64_t generation = 0;
    std::uint64_t previews = 0;  // Its shadow previews, 0 before any.
  };

  // --- Setup ---------------------------------------------------------------

  void CreateWindowAndDevice() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = WindowProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    type.lpszClassName = L"" TOON_KUMIHIMO_HOST_NAME;
    RegisterClassW(&type);
    RECT rect{0, 0, static_cast<LONG>(arguments_.width), static_cast<LONG>(arguments_.height)};
    const DWORD style = WS_OVERLAPPEDWINDOW;
    window_ = CreateWindowExW(0, type.lpszClassName, L"hydra-toon on Kumihimo", style,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr,
        instance, this);
    Require(window_ != nullptr, "CreateWindowExW failed");
    SetWindowLongPtrW(window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    // The client area, not the frame, has the requested extent.
    const UINT dpi = GetDpiForWindow(window_);
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);
    SetWindowPos(window_, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (!arguments_.smoke.empty() || !arguments_.measure.empty()) {
      ShowWindow(window_, SW_SHOWNOACTIVATE);
    }

    toon_lending::Presenting presenting;
    presenting.instance_extensions = {VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    presenting.device_extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    presenting.created = [this, instance](VkInstance vulkan) {
      VkWin32SurfaceCreateInfoKHR create{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
      create.hinstance = instance;
      create.hwnd = window_;
      Check(vkCreateWin32SurfaceKHR(vulkan, &create, nullptr, &surface_),
          "vkCreateWin32SurfaceKHR");
    };
    presenting.presents = [this](VkPhysicalDevice physical, std::uint32_t family) {
      VkBool32 supported = VK_FALSE;
      return vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface_, &supported) ==
                 VK_SUCCESS &&
             supported == VK_TRUE;
    };
    // The smoke runs under validation and synchronization validation; the
    // measurement does not, so the layer's cost is not counted.
    host_ = std::make_unique<toon_lending::Host>(Toon::VulkanHandoffRequirements(),
        !arguments_.smoke.empty(), std::move(presenting));
    device_ = host_->device();
    physical_ = host_->physical_device();
    queue_ = host_->queue();

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = host_->queue_family();
    Check(vkCreateCommandPool(device_, &pool, nullptr, &pool_), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = pool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    Check(vkAllocateCommandBuffers(device_, &allocate, &commands_), "vkAllocateCommandBuffers");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    Check(vkCreateFence(device_, &fence, nullptr, &fence_), "vkCreateFence");
    VkSemaphoreCreateInfo binary{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    Check(vkCreateSemaphore(device_, &binary, nullptr, &acquired_), "vkCreateSemaphore");
    VkSemaphoreTypeCreateInfo timeline_type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    timeline_type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo timeline{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &timeline_type};
    Check(vkCreateSemaphore(device_, &timeline, nullptr, &timeline_), "vkCreateSemaphore");
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    // The product is drawn at its own extent: nearest sampling at pixel
    // centres reads each texel exactly.
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Check(vkCreateSampler(device_, &sampler, nullptr, &sampler_), "vkCreateSampler");
    // Glyph atlas pages are sampled linearly, as Kumihimo's atlas requires.
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    Check(vkCreateSampler(device_, &sampler, nullptr, &atlas_sampler_), "vkCreateSampler");
    CreateSwapchain();
  }

  // Opens `path` through the native viewport's HydraScene and makes it the
  // shown scene, paused at its first time code so scripted runs see the same
  // frames. The whole replacement is prepared first: a stage that fails to
  // open leaves the shown scene, camera and transport as they were and
  // returns why.
  std::string LoadScene(const std::string& path) {
    std::unique_ptr<Toon::viewport::HydraScene> scene;
    Toon::FrameSnapshot snapshot;
    std::unique_ptr<Avatar> avatar;
    try {
      scene = Toon::viewport::HydraScene::Open(path);
      scene->Update(snapshot);
      avatar = StartAvatar(*scene, snapshot, path);
    } catch (const std::exception& failure) {
      return failure.what();
    }
    auto camera = std::make_unique<Toon::viewport::OrbitCamera>(scene->up_axis());
    camera->Frame(Toon::viewport::SceneBounds(snapshot));
    // A live avatar's session keeps its own time; the stage's stays put.
    const bool animated = !avatar && scene->end_time() > scene->start_time();
    if (animated) {
      playback_.Reset(scene->start_time(), scene->end_time(), scene->time_codes_per_second(),
          scene->start_time());
    } else {
      playback_.Reset(0, 0, 0, 0);
    }
    // The old session goes before the scene it was bound to.
    avatar_ = std::move(avatar);
    scene_ = std::move(scene);
    snapshot_ = std::move(snapshot);
    camera_ = std::move(camera);
    draws_ = Toon::ExtractDrawList(snapshot_);
    panel_state_.scene = std::filesystem::path(path).filename().string();
    synced_time_ = playback_.time();
    measurements_shown_ = 0;
    RestartClock();
    return {};
  }

  using Avatar = Toon::viewport::AvatarRuntime;

  // The session of `scene`'s avatar, its first result applied to `snapshot`;
  // null without a motion. Throws when the runtime refuses the avatar.
  std::unique_ptr<Avatar> StartAvatar(const Toon::viewport::HydraScene& scene,
      Toon::FrameSnapshot& snapshot, const std::string& path) {
    std::unique_ptr<Avatar> avatar;
#if TOON_KUMIHIMO_HAS_AVATAR_RUNTIME
    if (arguments_.avatar.motion.empty()) return avatar;
    // --avatar-model names the PMX of the stage given beside it, not of one
    // opened later.
    auto options = arguments_.avatar;
    if (path != arguments_.stage) options.model.clear();
    // A new epoch tells the adapter apart scenes whose ids coincide.
    avatar = Avatar::Start(scene, snapshot, ++avatar_epoch_, options);
    std::string error;
    Require(avatar->Apply(snapshot, false, error), "avatar runtime: " + error);
#else
    (void)scene;
    (void)snapshot;
    (void)path;
#endif
    return avatar;
  }

  void ControlAvatar(Avatar::Action action) {
    if (avatar_) avatar_->Control(action);
  }

  // The transport and the session continue from now.
  void RestartClock() { playback_clock_ = Toon::SteadyNanoseconds(); }

  // The newest evaluated values, read again right before the renderer writes
  // its fast buffers. Evaluates nothing.
  bool ReadLatest(Toon::FrameSnapshot& latest, std::string& error) {
    scene_->ReadFast(latest);
    if (!avatar_->Apply(latest, true, error)) return false;
    latest.view = draws_.view;
    latest.meters_per_unit = draws_.meters_per_unit;
    return true;
  }

  // A stage the Open File dialog, Ctrl+O or a script asked for, opened after
  // the frame in flight: the scene renderer is created again, since the new
  // scene's resource ids may repeat the old one's.
  void OpenRequested() {
    if (!open_path_) return;
    const std::string path = std::exchange(open_path_, std::nullopt).value();
    panel_state_.open_error = LoadScene(path);
    if (panel_state_.open_error.empty()) {
      RecreateSceneRenderer(samples_);
      RestartClock();
      std::cout << "Opened file: " << path << '\n';
    } else {
      std::cerr << TOON_KUMIHIMO_HOST_NAME ": open failed: " << panel_state_.open_error << '\n';
    }
  }

  // The system's file dialog, filtered to USD stages; nothing when canceled.
  std::optional<std::string> ChooseStage() {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&dialog))))
      return std::nullopt;
    const COMDLG_FILTERSPEC filters[] = {
        {L"USD stages", L"*.usd;*.usda;*.usdc;*.usdz"}, {L"All files", L"*.*"}};
    dialog->SetFileTypes(2, filters);
    dialog->SetTitle(L"Open a USD stage");
    std::optional<std::string> chosen;
    IShellItem* item = nullptr;
    PWSTR wide = nullptr;
    if (SUCCEEDED(dialog->Show(window_)) && SUCCEEDED(dialog->GetResult(&item)) &&
        SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wide))) {
      const std::u8string utf8 = std::filesystem::path(wide).u8string();
      chosen = std::string(utf8.begin(), utf8.end());
    }
    if (wide) CoTaskMemFree(wide);
    if (item) item->Release();
    dialog->Release();
    return chosen;
  }

  // The Inspector's overrides, applied as the native viewport applies its
  // overlay's: through the scene's transient override route, published by
  // ReadFast in this frame without a Hydra sync.
  void ApplyEdits() {
    const auto edits = panel_.TakeEdits();
    if (edits.empty()) return;
    // The session binds over the unoverridden scene and owns the values it
    // writes, as in the native hosts.
    if (avatar_) {
      panel_state_.open_error = "Overrides are off while the avatar runtime drives the scene.";
      return;
    }
    for (const auto& edit : edits.morphs) {
      if (!edit.weights)
        scene_->ClearMorphWeightsOverride(edit.mesh);
      else if (!scene_->SetMorphWeightsOverride(edit.mesh, *edit.weights))
        panel_state_.open_error = "Morph override rejected: the binding or weights changed.";
    }
    for (const auto& edit : edits.materials) {
      if (!edit.values)
        scene_->ClearMaterialParametersOverride(edit.material);
      else if (!scene_->SetMaterialParametersOverride(edit.material, *edit.values))
        panel_state_.open_error = "Material override rejected: the binding or structure changed.";
    }
    scene_->ReadFast(snapshot_);
    draws_ = Toon::ExtractDrawList(snapshot_);
  }

  // Advances the transport by the time since the last frame and evaluates
  // the stage at a new time code: one Hydra sync and a new draw list, whose
  // per-frame settings Frame sets again.
  void Animate() {
    const std::int64_t now = Toon::SteadyNanoseconds();
    const double elapsed = static_cast<double>(now - playback_clock_) / 1e9;
    playback_clock_ = now;
    if (avatar_) {
      // One request a frame; the session owns its fixed ticks and catch-up.
      avatar_->Tick(elapsed);
      scene_->Update(snapshot_);
      std::string error;
      Require(avatar_->Apply(snapshot_, false, error), "avatar runtime: " + error);
      draws_ = Toon::ExtractDrawList(snapshot_);
      return;
    }
    playback_.Advance(elapsed);
    if (!playback_.available() || playback_.time() == synced_time_) return;
    synced_time_ = playback_.time();
    scene_->SetTime(synced_time_);
    scene_->Update(snapshot_);
    draws_ = Toon::ExtractDrawList(snapshot_);
  }

  // The scene renderer at `samples_`. The handoff renderer has no sample
  // count of its own to change, so an MSAA change creates it again.
  void CreateSceneRenderer() {
    Toon::FrameStatus status = Toon::FrameStatus::Fail;
    std::string error;
    renderer_ = Toon::CreateHandoffRenderer(host_->Lend(),
        Toon::SceneShadersIn(arguments_.shaders), status, error, {samples_});
    Require(renderer_ != nullptr, error);
    Require(renderer_->SetBackground({Toon::BackgroundMode::Transparent, {}}, error), error);
    if (avatar_) {
      renderer_->SetLateFrameSource({[](void* context, Toon::FrameSnapshot& latest, std::string& why) {
        return static_cast<App*>(context)->ReadLatest(latest, why);
      }, this});
    }
  }

  // After WaitFrame: the old renderer's slots leave Kumihimo before their
  // views go, and its teardown waits for the host's release values.
  void RecreateSceneRenderer(std::uint32_t samples) {
    UnbindSlots();
    handoff_width_ = handoff_height_ = 0;
    renderer_.reset();
    samples_ = samples;
    CreateSceneRenderer();
  }

  void CreateRenderers() {
    CreateSceneRenderer();

    const std::filesystem::path directory = arguments_.kumihimo_shaders;
    checkerboard_ = std::make_unique<toon_kumihimo::Checkerboard>(device_, pass_,
        ReadSpirv(directory / "checkerboard.vert.spv"), ReadSpirv(directory / "checkerboard.frag.spv"));
    kumihimo_vertex_ = ReadSpirv(directory / "primitive.vertex.spv");
    kumihimo_fragment_ = ReadSpirv(directory / "primitive.fragment.spv");
    kumihimo_image_ = ReadSpirv(directory / "primitive.image.spv");
    kumihimo_batch_ = ReadSpirv(directory / "primitive.batch.spv");
    kumihimo::VulkanContext context;
    context.physical_device = physical_;
    context.device = device_;
    context.render_pass = pass_;
    context.format = format_;
    context.vertex_spirv = kumihimo_vertex_;
    context.fragment_spirv = kumihimo_fragment_;
    context.image_spirv = kumihimo_image_;
    context.batch_vertex_spirv = kumihimo_batch_;
    // Ring slots and their shadow previews, the readback upload and up to 16
    // glyph atlas pages.
    context.max_images = 64;
    context.placeholder_text = true;
    kumihimo_ = std::make_unique<kumihimo::VulkanRenderer>(context);
  }

  void CreateSwapchain() {
    VkSurfaceCapabilitiesKHR capabilities{};
    Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &capabilities),
        "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    if (format_ == VK_FORMAT_UNDEFINED) {
      std::uint32_t count = 0;
      vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr);
      std::vector<VkSurfaceFormatKHR> formats(count);
      vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data());
      for (const VkFormat wanted : {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
        for (const auto& format : formats) {
          if (format_ == VK_FORMAT_UNDEFINED && format.format == wanted &&
              format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            format_ = wanted;
          }
        }
      }
      Require(format_ != VK_FORMAT_UNDEFINED, "the surface has no 8-bit sRGB format");
      CreateRenderPass();
    }
    Require((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0 ||
                arguments_.smoke.empty(),
        "the smoke reads the swapchain back, which needs transfer-source usage");
    extent_ = capabilities.currentExtent;
    if (extent_.width == UINT32_MAX) {
      RECT client{};
      GetClientRect(window_, &client);
      extent_ = {static_cast<std::uint32_t>(client.right), static_cast<std::uint32_t>(client.bottom)};
    }
    if (extent_.width == 0 || extent_.height == 0) return;
    VkSwapchainCreateInfoKHR create{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    create.surface = surface_;
    create.minImageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount != 0) {
      create.minImageCount = std::min(create.minImageCount, capabilities.maxImageCount);
    }
    create.imageFormat = format_;
    create.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    create.imageExtent = extent_;
    create.imageArrayLayers = 1;
    create.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                        (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    create.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    create.preTransform = capabilities.currentTransform;
    create.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    create.presentMode = PresentMode();
    create.clipped = VK_TRUE;
    Check(vkCreateSwapchainKHR(device_, &create, nullptr, &swapchain_), "vkCreateSwapchainKHR");
    std::uint32_t count = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &count, nullptr);
    images_.resize(count);
    vkGetSwapchainImagesKHR(device_, swapchain_, &count, images_.data());
    for (const VkImage image : images_) {
      VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      view.image = image;
      view.viewType = VK_IMAGE_VIEW_TYPE_2D;
      view.format = format_;
      view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      VkImageView created = VK_NULL_HANDLE;
      Check(vkCreateImageView(device_, &view, nullptr, &created), "vkCreateImageView");
      views_.push_back(created);
      VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
      framebuffer.renderPass = pass_;
      framebuffer.attachmentCount = 1;
      framebuffer.pAttachments = &created;
      framebuffer.width = extent_.width;
      framebuffer.height = extent_.height;
      framebuffer.layers = 1;
      VkFramebuffer made = VK_NULL_HANDLE;
      Check(vkCreateFramebuffer(device_, &framebuffer, nullptr, &made), "vkCreateFramebuffer");
      framebuffers_.push_back(made);
    }
    // One render-finished semaphore per swapchain image: presentation may
    // still hold an image's semaphore when the next frame acquires another.
    while (finished_.size() < images_.size()) {
      VkSemaphoreCreateInfo binary{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
      VkSemaphore semaphore = VK_NULL_HANDLE;
      Check(vkCreateSemaphore(device_, &binary, nullptr, &semaphore), "vkCreateSemaphore");
      finished_.push_back(semaphore);
    }
    const UINT dpi = GetDpiForWindow(window_);
    scale_ = static_cast<float>(dpi == 0 ? 96 : dpi) / 96.0F;
  }

  // FIFO, except in a measurement: there the frame loop is not paced by the
  // display, so frame time and GPU clocks follow the work.
  VkPresentModeKHR PresentMode() {
    if (arguments_.measure.empty()) return present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    std::uint32_t count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &count, modes.data());
    for (const VkPresentModeKHR wanted :
        {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}) {
      if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) {
        return present_mode_ = wanted;
      }
    }
    return present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
  }

  void DestroySwapchain() {
    for (const VkFramebuffer framebuffer : framebuffers_) {
      vkDestroyFramebuffer(device_, framebuffer, nullptr);
    }
    for (const VkImageView view : views_) vkDestroyImageView(device_, view, nullptr);
    framebuffers_.clear();
    views_.clear();
    images_.clear();
    if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
  }

  void RecreateSwapchain() {
    WaitFrame();
    Check(vkDeviceWaitIdle(device_), "vkDeviceWaitIdle");
    DestroySwapchain();
    CreateSwapchain();
    ++panel_state_.swapchain_recreates;
    resized_ = false;
  }

  void CreateRenderPass() {
    VkAttachmentDescription attachment{};
    attachment.format = format_;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    // In: the acquire semaphore's wait at colour output. Out: the smoke's
    // copy of the presented image.
    VkSubpassDependency dependencies[2]{};
    dependencies[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, 0};
    dependencies[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo create{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    create.attachmentCount = 1;
    create.pAttachments = &attachment;
    create.subpassCount = 1;
    create.pSubpasses = &subpass;
    create.dependencyCount = 2;
    create.pDependencies = dependencies;
    Check(vkCreateRenderPass(device_, &create, nullptr, &pass_), "vkCreateRenderPass");
  }

  [[nodiscard]] std::uint32_t MemoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physical_, &memory);
    for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
      if ((bits & (1U << i)) != 0 && (memory.memoryTypes[i].propertyFlags & flags) == flags) {
        return i;
      }
    }
    throw std::runtime_error("no suitable memory type");
  }

  void CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags flags,
      VkBuffer& buffer, VkDeviceMemory& memory, void*& mapped) {
    VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    create.size = size;
    create.usage = usage;
    Check(vkCreateBuffer(device_, &create, nullptr, &buffer), "vkCreateBuffer");
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, buffer, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, flags);
    Check(vkAllocateMemory(device_, &allocate, nullptr, &memory), "vkAllocateMemory");
    Check(vkBindBufferMemory(device_, buffer, memory, 0), "vkBindBufferMemory");
    Check(vkMapMemory(device_, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
  }

  // --- The readback path's upload image -------------------------------------

  void DestroyUpload() {
    if (upload_.view) vkDestroyImageView(device_, upload_.view, nullptr);
    if (upload_.image) vkDestroyImage(device_, upload_.image, nullptr);
    if (upload_.memory) vkFreeMemory(device_, upload_.memory, nullptr);
    if (upload_.staging) vkDestroyBuffer(device_, upload_.staging, nullptr);
    if (upload_.staging_memory) vkFreeMemory(device_, upload_.staging_memory, nullptr);
    upload_ = {};
  }

  // After WaitFrame: the old image's last Kumihimo frame has been retired.
  void EnsureUpload(std::uint32_t width, std::uint32_t height) {
    if (upload_.image && upload_.width == width && upload_.height == height) return;
    if (upload_.handle != 0) Check(kumihimo_->unbind_image({upload_.handle}), "unbind upload");
    DestroyUpload();
    upload_.width = width;
    upload_.height = height;
    VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    create.imageType = VK_IMAGE_TYPE_2D;
    // The product's own format: linear values, as a handed-off slot.
    create.format = VK_FORMAT_R8G8B8A8_UNORM;
    create.extent = {width, height, 1};
    create.mipLevels = create.arrayLayers = 1;
    create.samples = VK_SAMPLE_COUNT_1_BIT;
    create.tiling = VK_IMAGE_TILING_OPTIMAL;
    create.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    Check(vkCreateImage(device_, &create, nullptr, &upload_.image), "vkCreateImage");
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device_, upload_.image, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex =
        MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    Check(vkAllocateMemory(device_, &allocate, nullptr, &upload_.memory), "vkAllocateMemory");
    Check(vkBindImageMemory(device_, upload_.image, upload_.memory, 0), "vkBindImageMemory");
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = upload_.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = create.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    Check(vkCreateImageView(device_, &view, nullptr, &upload_.view), "vkCreateImageView");
    CreateBuffer(static_cast<VkDeviceSize>(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        upload_.staging, upload_.staging_memory, upload_.mapped);
    upload_.handle = next_handle_++;
    Check(kumihimo_->bind_image({upload_.handle}, upload_.view, sampler_,
              kumihimo::ImageAlpha::premultiplied),
        "bind upload");
  }

  void RecordUpload(const Toon::ColorProduct& color) {
    auto* destination = static_cast<std::uint8_t*>(upload_.mapped);
    for (std::uint32_t row = 0; row < color.height; ++row) {
      std::memcpy(destination + static_cast<std::size_t>(row) * color.width * 4,
          color.payload.data() + static_cast<std::size_t>(row) * color.row_pitch,
          static_cast<std::size_t>(color.width) * 4);
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = upload_.initialized ? VK_ACCESS_SHADER_READ_BIT : 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = upload_.initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                            : VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = upload_.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {color.width, color.height, 1};
    vkCmdCopyBufferToImage(commands_, upload_.staging, upload_.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    upload_.initialized = true;
  }

  // --- The glyph atlas -------------------------------------------------------

  void DestroyAtlas() {
    for (auto& page : atlas_) {
      if (page.view) vkDestroyImageView(device_, page.view, nullptr);
      if (page.image) vkDestroyImage(device_, page.image, nullptr);
      if (page.memory) vkFreeMemory(device_, page.memory, nullptr);
      if (page.staging) vkDestroyBuffer(device_, page.staging, nullptr);
      if (page.staging_memory) vkFreeMemory(device_, page.staging_memory, nullptr);
    }
    atlas_.clear();
  }

  // After WaitFrame: every page is free to rewrite. A page is created and
  // bound the first time a frame needs it, at the atlas's fixed page size.
  void RecordAtlas(const std::vector<kumihimo::GlyphAtlasPage>& pages) {
    for (std::size_t index = 0; index < pages.size(); ++index) {
      const auto& source = pages[index];
      Require(source.image.value == kAtlasHandles + index, "unexpected glyph atlas page handle");
      if (index == atlas_.size()) {
        AtlasPage page;
        page.size = source.size;
        VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        create.imageType = VK_IMAGE_TYPE_2D;
        // Coverage is linear alpha, so the page is UNORM, never sRGB.
        create.format = VK_FORMAT_R8G8B8A8_UNORM;
        create.extent = {page.size, page.size, 1};
        create.mipLevels = create.arrayLayers = 1;
        create.samples = VK_SAMPLE_COUNT_1_BIT;
        create.tiling = VK_IMAGE_TILING_OPTIMAL;
        create.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        Check(vkCreateImage(device_, &create, nullptr, &page.image), "vkCreateImage");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device_, page.image, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex =
            MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Check(vkAllocateMemory(device_, &allocate, nullptr, &page.memory), "vkAllocateMemory");
        Check(vkBindImageMemory(device_, page.image, page.memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = page.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = create.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Check(vkCreateImageView(device_, &view, nullptr, &page.view), "vkCreateImageView");
        CreateBuffer(static_cast<VkDeviceSize>(page.size) * page.size * 4,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            page.staging, page.staging_memory, page.mapped);
        atlas_.push_back(page);
        Check(kumihimo_->bind_image({kAtlasHandles + index}, page.view, atlas_sampler_,
                  kumihimo::ImageAlpha::straight),
            "bind glyph atlas page");
      }
      AtlasPage& page = atlas_[index];
      Require(page.size == source.size, "glyph atlas page size changed");
      auto* destination = static_cast<std::uint8_t*>(page.mapped);
      for (std::size_t texel = 0; texel < source.coverage.size(); ++texel) {
        destination[texel * 4 + 0] = 255;
        destination[texel * 4 + 1] = 255;
        destination[texel * 4 + 2] = 255;
        destination[texel * 4 + 3] = source.coverage[texel];
      }
      VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      barrier.srcAccessMask = page.initialized ? VK_ACCESS_SHADER_READ_BIT : 0;
      barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.oldLayout = page.initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                           : VK_IMAGE_LAYOUT_UNDEFINED;
      barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.image = page.image;
      barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {page.size, page.size, 1};
      vkCmdCopyBufferToImage(commands_, page.staging, page.image,
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
      page.initialized = true;
    }
  }

  // --- The smoke's swapchain readback ---------------------------------------

  void DestroyReadback() {
    if (readback_.buffer) vkDestroyBuffer(device_, readback_.buffer, nullptr);
    if (readback_.memory) vkFreeMemory(device_, readback_.memory, nullptr);
    readback_ = {};
  }

  void RecordCapture(VkImage image) {
    const VkDeviceSize size = static_cast<VkDeviceSize>(extent_.width) * extent_.height * 4;
    if (readback_.size != size) {
      DestroyReadback();
      CreateBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
              VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
          readback_.buffer, readback_.memory, readback_.mapped);
      readback_.size = size;
    }
    // The render pass's dependency into transfer made its writes available
    // there; this barrier chains after it and only changes the layout.
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {extent_.width, extent_.height, 1};
    vkCmdCopyImageToBuffer(commands_, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        readback_.buffer, 1, &copy);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  }

  // --- Frames ---------------------------------------------------------------

  bool Pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (message.message == WM_QUIT) return false;
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    if (input_error_)
      std::rethrow_exception(input_error_);
    return !closed_;
  }

  // Waits for the host's previous frame, retires it in Kumihimo, and unbinds
  // handles of older ring generations, whose slots the renderer may destroy
  // once their releases are reached.
  void WaitFrame() {
    if (!submitted_) return;
    Check(vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    Check(vkResetFences(device_, 1, &fence_), "vkResetFences");
    submitted_ = false;
    kumihimo_->retire(kumihimo_frame_);
    UnbindSlots(generation_);
  }

  // Takes every slot's images out of Kumihimo but those of generation
  // `kept`; no frame that drew them may be in flight.
  void UnbindSlots(std::uint64_t kept = 0) {
    std::erase_if(slot_handles_, [&](const auto& entry) {
      const SlotHandle& slot = entry.second;
      if (slot.generation == kept) return false;
      Check(kumihimo_->unbind_image({slot.handle}), "unbind old slot");
      if (slot.previews != 0)
        Check(kumihimo_->unbind_image({slot.previews}), "unbind old slot's previews");
      return true;
    });
  }

  std::uint64_t BindView(std::uintptr_t view) {
    const std::uint64_t handle = next_handle_++;
    Check(kumihimo_->bind_image({handle}, reinterpret_cast<VkImageView>(view), sampler_,
              kumihimo::ImageAlpha::premultiplied),
        "bind handed-off slot");
    return handle;
  }

  // The handles of a slot's product and, once a frame drew them, its shadow
  // previews, which both live as long as the slot.
  const SlotHandle& HandlesFor(const Toon::HandoffImage& image) {
    SlotHandle& slot = slot_handles_[{image.generation, image.slot}];
    if (slot.handle == 0) slot = {BindView(image.view), image.generation, 0};
    if (slot.previews == 0 && image.shadow_previews.view != 0)
      slot.previews = BindView(image.shadow_previews.view);
    return slot;
  }

  struct FrameResult {
    bool drawn = false;
    double frame_ms = 0;
    double render_ms = 0;
    double scene_ms = 0;         // Edits, the session's ticks and extraction.
    double ui_ms = 0;            // The Inspector's update.
    Toon::ColorProduct product;  // The frame's product, when captured.
    Toon::CompositeBackground background;  // What lies behind it.
    std::vector<std::uint8_t> presented;
  };

  // The bones and joints of the stage's skeletons over the scene image, as
  // the native viewport draws them: projected into the product's texels,
  // which Kumihimo places in the scene pane.
  std::vector<kumihimo::DrawCommand> SkeletonOverlay(
      const kumihimo::ExternalTextureRequest& request, const kumihimo::ExternalTexture& scene) {
    std::vector<kumihimo::DrawCommand> overlay;
    const auto view = panel_.skeleton_view();
    if (!view.show || skeletons_.empty()) return overlay;
    const float w = static_cast<float>(scene.size.width), h = static_cast<float>(scene.size.height);
    // SceneRequest gives only panes with an area, so every texel has a place.
    const auto place = [&](Toon::Float2 texel) {
      return kumihimo::external_texture_point(request, scene, {texel.x, texel.y}).value_or(kumihimo::Point{});
    };
    constexpr kumihimo::Color bone{70.0F / 255.0F, 220.0F / 255.0F, 1.0F, 230.0F / 255.0F};
    constexpr kumihimo::Color chosen{1.0F, 230.0F / 255.0F, 60.0F / 255.0F, 1.0F};
    for (const auto& skeleton : skeletons_) {
      // One path per skeleton for the bones in its own colour; the
      // highlighted joint's bone is drawn on its own.
      kumihimo::VectorPath bones;
      std::vector<kumihimo::DrawCommand> joints;
      for (const auto& joint : skeleton.joints) {
        const bool selected = view.skeleton == skeleton.path && view.joint == joint.name;
        const auto& color = selected ? chosen : bone;
        if (joint.parent >= 0 && static_cast<std::size_t>(joint.parent) < skeleton.joints.size()) {
          if (const auto segment = Toon::viewport::ProjectBone(draws_.view,
                  skeleton.joints[static_cast<std::size_t>(joint.parent)].world, joint.world, w, h)) {
            if (selected) {
              kumihimo::VectorPath own;
              own.move_to(place(segment->start));
              own.line_to(place(segment->end));
              joints.push_back(kumihimo::DrawPath{std::move(own), std::nullopt,
                  kumihimo::PathStroke{color, 2.0F, kumihimo::StrokeCap::round}});
            } else {
              bones.move_to(place(segment->start));
              bones.line_to(place(segment->end));
            }
          }
        }
        const auto pixel = Toon::viewport::ProjectJoint(draws_.view, joint.world, w, h);
        if (!pixel) continue;
        const auto at = place(*pixel);
        const float radius = selected ? 5.0F : 3.0F;
        kumihimo::DrawRect dot;
        dot.rect = {{at.x - radius, at.y - radius}, {2.0F * radius, 2.0F * radius}};
        dot.color = color;
        dot.shape = kumihimo::FillShape::ellipse;
        dot.antialias = true;
        joints.push_back(dot);
        if (view.labels || selected) {
          if (auto label = panel_.Label(joint.name, {at.x + 6.0F, at.y}, color))
            joints.push_back(std::move(*label));
        }
      }
      if (!bones.verbs.empty())
        overlay.push_back(kumihimo::DrawPath{std::move(bones), std::nullopt,
            kumihimo::PathStroke{bone, 2.0F, kumihimo::StrokeCap::round}});
      overlay.insert(overlay.end(), std::make_move_iterator(joints.begin()),
          std::make_move_iterator(joints.end()));
    }
    return overlay;
  }

  // One frame. With `capture`, the product of this frame and the presented
  // image are returned for comparison.
  FrameResult Frame(bool capture = false) {
    FrameResult result;
    const std::int64_t start = Toon::SteadyNanoseconds();
    if (resized_) RecreateSwapchain();
    if (swapchain_ == VK_NULL_HANDLE) return result;
    const kumihimo::Size logical{
        LogicalLength(extent_.width, scale_), LogicalLength(extent_.height, scale_)};
    const std::int64_t scene_start = start;
    ApplyEdits();
    Animate();
    const std::int64_t scene_end = Toon::SteadyNanoseconds();
    result.scene_ms = Milliseconds(scene_start, scene_end);
    panel_state_.avatar = avatar_ ? &avatar_->status() : nullptr;
    panel_state_.hydra_syncs = scene_->sync_count();
    panel_state_.scene_values = &snapshot_;
    // Skeletons at the shown time, read only while the Skeleton section is
    // open or the bones are drawn (as of the last update).
    if (panel_.wants_skeletons()) {
      skeletons_ = scene_->ReadSkeletons();
      panel_state_.skeletons = &skeletons_;
    } else {
      skeletons_.clear();
      panel_state_.skeletons = nullptr;
    }
    const std::int64_t skeletons_end = Toon::SteadyNanoseconds();
    panel_state_.animated = playback_.available();
    panel_state_.playing = playback_.playing();
    panel_state_.time = playback_.time();
    panel_state_.start = playback_.start();
    panel_state_.end = playback_.end();
    panel_state_.codes_per_second = playback_.codes_per_second();
    const std::int64_t ui = Toon::SteadyNanoseconds();
    // Numbers that change every frame cannot be read; a scripted run compares
    // them, so it shows every one.
    panel_state_.refresh = !arguments_.smoke.empty() || ui - measurements_shown_ >= kMeasurementRefresh;
    if (panel_state_.refresh) measurements_shown_ = ui;
    panel_.Update(panel_state_, logical);
    result.ui_ms = static_cast<double>(Toon::SteadyNanoseconds() - ui) / 1e6;
    // The scene pane's request sizes the product: one texel per physical
    // pixel of its content box.
    const auto request = panel_.SceneRequest(scale_);
    if (!request) return result;
    scene_pixels_ = Pixels(request->content);
    const std::uint32_t width = request->extent.width;
    const std::uint32_t height = request->extent.height;
    const std::int64_t wait_start = Toon::SteadyNanoseconds();
    WaitFrame();
    std::uint32_t index = 0;
    const VkResult acquired = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX,
        acquired_, VK_NULL_HANDLE, &index);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
      resized_ = true;
      return result;
    }
    if (acquired != VK_SUBOPTIMAL_KHR) Check(acquired, "vkAcquireNextImageKHR");

    const std::int64_t wait_end = Toon::SteadyNanoseconds();
    OpenRequested();
    // OpenRequested may have replaced the session the last update showed.
    panel_state_.avatar = avatar_ ? &avatar_->status() : nullptr;
    draws_.view = camera_->View(static_cast<float>(width) / static_cast<float>(height));
    // Hydra does not carry the stage's unit, which world outline widths need.
    draws_.meters_per_unit = scene_->meters_per_unit();
    // The Inspector's controls, applied as the native viewport applies its
    // overlay's: per-frame values of the draw list.
    const auto settings = panel_.settings();
    if (settings.samples != samples_) {
      RecreateSceneRenderer(settings.samples);
      ++panel_state_.sample_changes;
    }
    playback_.SetSpeed(settings.playback_speed);
    playback_.SetLoop(settings.loop);
    result.background = settings.background;
    draws_.outlines = settings.outlines;
    draws_.shadows = settings.shadows;
    draws_.mmd_self_shadow = settings.mmd_self_shadow;
    draws_.mmd_morph_tints = settings.mmd_morph_tints;
    draws_.shadow_settings = settings.shadow_settings;
    draws_.lighting = settings.lighting;
    std::string error;
    Toon::HandoffImage held;
    SlotHandle handles;
    const bool handoff = handoff_;
    const bool save = std::exchange(save_capture_, false);
    const std::int64_t render_start = Toon::SteadyNanoseconds();
    if (handoff) {
      // A new extent starts a new ring generation, whose RenderHandoff may
      // destroy the old slots: their Kumihimo handles go first. WaitFrame
      // retired every frame that drew them.
      if (width != handoff_width_ || height != handoff_height_) {
        UnbindSlots();
        handoff_width_ = width;
        handoff_height_ = height;
      }
      if (capture || save) renderer_->RequestCapture();
      Require(renderer_->SetShadowPreviews(panel_.wants_shadow_previews(), error), error);
      Toon::HandoffImage image;
      const auto status = renderer_->RenderHandoff(draws_, width, height, image, error);
      Require(status == Toon::HandoffStatus::Rendered, "RenderHandoff: " + error);
      Require(renderer_->Acquire(held), "no handed-off frame to acquire");
      generation_ = held.generation;
      handles = HandlesFor(held);
    } else {
      Require(renderer_->Render(draws_, width, height, color_, depth_, error), error);
      EnsureUpload(width, height);
      handles.handle = upload_.handle;
    }
    result.render_ms = Milliseconds(render_start, Toon::SteadyNanoseconds());
    // The avatar is a premultiplied image in the scene pane, over the
    // background and under the bones and the toolbar.
    const std::int64_t overlay_start = Toon::SteadyNanoseconds();
    kumihimo::ExternalTexture scene{"scene", {handles.handle}, {width, height}, {{0, 0}, {1, 1}}, {}};
    scene.overlay.commands = SkeletonOverlay(*request, scene);
    std::vector<kumihimo::ExternalTexture> textures{std::move(scene)};
    // The Shadow views section shows each tile of the slot's one preview
    // image; it lists this frame's views from the next update on.
    const auto& previews = held.shadow_previews;
    for (std::uint32_t view = 0; view < previews.count; ++view)
      textures.push_back({toon_kumihimo::Panel::ShadowSlot(view), {handles.previews},
          {previews.tile * 2, previews.tile * 2},
          {{static_cast<float>(view % 2) / 2, static_cast<float>(view / 2) / 2}, {0.5F, 0.5F}}, {}});
    panel_state_.shadow_tiles.assign(previews.views.begin(), previews.views.begin() + previews.count);
    panel_.BindTextures(std::move(textures));
    const std::int64_t overlay_end = Toon::SteadyNanoseconds();

    const auto& statistics = renderer_->statistics();
    panel_state_.handoff = handoff;
    panel_state_.frame = statistics.latency.frame;
    panel_state_.width = width;
    panel_state_.height = height;
    panel_state_.samples = statistics.samples;
    panel_state_.generation = handoff ? generation_ : 0;
    panel_state_.readback_bytes = statistics.readback_bytes;
    panel_state_.gpu_timing = statistics.gpu_timing;
    if (statistics.gpu_timing) panel_state_.gpu_ms = statistics.gpu_frame_ms;
    panel_state_.device = statistics.device_name;
    panel_state_.shadow_views = statistics.shadow_views;
    panel_state_.shadow_unviewed = statistics.shadow_unviewed;
    panel_state_.shadow_resolution = statistics.shadow_resolution;
    panel_state_.shadow_layers = statistics.shadow_layers;
    panel_state_.shadow_memory_bytes = statistics.shadow_memory_bytes;
    panel_state_.meshes = draws_.draws.size();
    panel_state_.lights = draws_.lights.size();
    panel_state_.counts = Toon::viewport::CountScene(draws_);
    panel_state_.draws = statistics.draws;
    panel_state_.outline_draws = statistics.outline_draws;
    panel_state_.shadow_caster_draws = statistics.shadow_caster_draws;
    // A renderer created again for a new MSAA count starts its counts at zero.
    const auto count = [](toon_kumihimo::UploadCount& count, std::uint64_t session) {
      count.last = session >= count.session ? session - count.session : session;
      count.session = session;
    };
    count(panel_state_.topology, statistics.topology_uploads);
    count(panel_state_.points, statistics.point_uploads);
    count(panel_state_.materials, statistics.material_writes);
    count(panel_state_.textures, statistics.texture_uploads);
    count(panel_state_.skins, statistics.skin_uploads);
    count(panel_state_.poses, statistics.pose_writes);
    count(panel_state_.morphs, statistics.morph_uploads);
    count(panel_state_.morph_weights, statistics.morph_weight_writes);
    panel_state_.frames_rendered = statistics.frames_rendered;
    panel_state_.pipelines_created = statistics.pipelines_created;
    const auto& ring = renderer_->handoff_statistics();
    panel_state_.slots = ring.slots;
    panel_state_.held = ring.held;
    panel_state_.frames_handed_off = ring.frames_handed_off;
    panel_state_.release_waits = ring.release_waits;
    panel_state_.validation = host_->validation();
    panel_state_.validation_messages = host_->messages().count;
    // The Inspector's Inter and JetBrains Mono runs as images of atlas pages.
    const std::int64_t prepare_start = Toon::SteadyNanoseconds();
    const auto glyphs = panel_.Prepare(scale_, {kAtlasHandles});
    const std::int64_t prepare_end = Toon::SteadyNanoseconds();
    Check(vkResetCommandBuffer(commands_, 0), "vkResetCommandBuffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Check(vkBeginCommandBuffer(commands_, &begin), "vkBeginCommandBuffer");
    if (!handoff) RecordUpload(color_);
    RecordAtlas(glyphs.pages);
    VkClearValue clear{};
    const auto& behind = result.background.color;
    clear.color = {{behind.x, behind.y, behind.z, 1.0F}};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = pass_;
    pass.framebuffer = framebuffers_[index];
    pass.renderArea = {{0, 0}, extent_};
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(commands_, &pass, VK_SUBPASS_CONTENTS_INLINE);
    if (result.background.checkerboard)
      checkerboard_->Record(commands_, extent_, scene_pixels_, result.background);
    kumihimo_->set_target({commands_, extent_});
    Check(kumihimo_->submit({kumihimo_frame_ + 1, logical, scale_}, glyphs.draw_list),
        "Kumihimo submit");
    ++kumihimo_frame_;
    vkCmdEndRenderPass(commands_);
    if (capture) RecordCapture(images_[index]);
    Check(vkEndCommandBuffer(commands_), "vkEndCommandBuffer");

    // Waits: the swapchain image at colour output, and on the handoff path
    // the frame's timeline value where Kumihimo samples it.
    std::vector<VkSemaphore> waits{acquired_};
    std::vector<VkPipelineStageFlags> stages{VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    std::vector<std::uint64_t> wait_values{0};
    if (handoff) {
      waits.push_back(reinterpret_cast<VkSemaphore>(held.semaphore));
      stages.push_back(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
      wait_values.push_back(held.value);
    }
    const VkSemaphore signals[] = {finished_[index], timeline_};
    const std::uint64_t signal_values[] = {0, ++timeline_value_};
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.waitSemaphoreValueCount = static_cast<std::uint32_t>(wait_values.size());
    values.pWaitSemaphoreValues = wait_values.data();
    values.signalSemaphoreValueCount = 2;
    values.pSignalSemaphoreValues = signal_values;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, &values};
    submit.waitSemaphoreCount = static_cast<std::uint32_t>(waits.size());
    submit.pWaitSemaphores = waits.data();
    submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands_;
    submit.signalSemaphoreCount = 2;
    submit.pSignalSemaphores = signals;
    Check(vkQueueSubmit(queue_, 1, &submit, fence_), "vkQueueSubmit");
    submitted_ = true;
    if (handoff) {
      // The slot returns to the ring once this frame's read has executed.
      Require(renderer_->Release(held, reinterpret_cast<std::uintptr_t>(timeline_),
                  timeline_value_, error),
          "Release: " + error);
    }

    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &finished_[index];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &index;
    const VkResult presented = vkQueuePresentKHR(queue_, &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) {
      resized_ = true;
    } else {
      Check(presented, "vkQueuePresentKHR");
    }

    if (capture || save) {
      WaitFrame();
      if (handoff) {
        Require(renderer_->TakeCapture(result.product, error), "TakeCapture: " + error);
      } else {
        result.product = color_;
      }
    }
    if (capture) {
      result.presented.assign(static_cast<const std::uint8_t*>(readback_.mapped),
          static_cast<const std::uint8_t*>(readback_.mapped) + readback_.size);
    }
    if (save) SaveCapture(result.product, result.background);
    result.drawn = true;
    const std::int64_t end = Toon::SteadyNanoseconds();
    result.frame_ms = Milliseconds(start, end);
    timing_.cpu[0].Push(last_start_ == 0 ? result.frame_ms : Milliseconds(last_start_, start));
    timing_.cpu[1].Push(Milliseconds(scene_start, scene_end));
    timing_.cpu[2].Push(Milliseconds(scene_end, skeletons_end));
    timing_.cpu[3].Push(result.ui_ms);
    timing_.cpu[4].Push(Milliseconds(wait_start, wait_end));
    timing_.cpu[5].Push(Milliseconds(overlay_start, overlay_end));
    timing_.cpu[6].Push(result.render_ms);
    timing_.cpu[7].Push(Milliseconds(prepare_start, prepare_end));
    timing_.cpu[8].Push(Milliseconds(prepare_end, end));
    timing_.cpu[9].Push(result.frame_ms);
    // A renderer created again for a new MSAA count has no timed frame yet.
    if (statistics.gpu_timing && statistics.gpu_frame != 0 &&
        statistics.gpu_frame != timing_.gpu_frame) {
      timing_.gpu_frame = statistics.gpu_frame;
      const auto& gpu = statistics.gpu;
      const std::array<double, kGpuRows.size()> times{gpu.uploads, gpu.shadow, gpu.slot_wait,
          gpu.unlit, gpu.outline, gpu.opaque, gpu.transparent, gpu.resolve, gpu.scene,
          gpu.shadow_previews, gpu.copy,
          statistics.gpu_frame_ms - gpu.slot_wait, statistics.gpu_frame_ms};
      for (std::size_t i = 0; i < times.size(); ++i) timing_.gpu[i].Push(times[i]);
    }
    const auto& latency = statistics.latency;
    timing_.latency[0].Push(latency.pose_write_ms);
    timing_.latency[1].Push(latency.morph_write_ms);
    timing_.latency[2].Push(latency.material_write_ms);
    timing_.latency[3].Push(latency.shadow_fit_ms);
    last_start_ = start;
    // The tables' summaries, refreshed as often as the native overlay's.
    if (end - timing_.refreshed >= kTimingRefresh) {
      timing_.refreshed = end;
      const auto rows = [](const auto& series, const auto& names) {
        std::vector<toon_kumihimo::PanelState::TimingRow> out;
        for (std::size_t i = 0; i < series.size(); ++i)
          out.push_back({names[i].first, names[i].second, series[i].Summarize()});
        return out;
      };
      panel_state_.cpu_timing = rows(timing_.cpu, kCpuRows);
      panel_state_.gpu_timing_rows = rows(timing_.gpu, kGpuRows);
      panel_state_.latency_timing = rows(timing_.latency, kLatencyRows);
      ++panel_state_.timing_revision;
    }
    panel_state_.frame_ms = result.frame_ms;
    panel_state_.render_ms = result.render_ms;
    return result;
  }

  // Frames until one is drawn, pumping messages between them.
  FrameResult Drawn(bool capture) {
    for (int attempt = 0; attempt < 64; ++attempt) {
      Require(Pump(), "the window closed during a scripted run");
      FrameResult result = Frame(capture);
      if (result.drawn) return result;
    }
    throw std::runtime_error("no frame could be drawn");
  }

  void ResizeClient(std::uint32_t width, std::uint32_t height) {
    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(window_));
    SetWindowPos(window_, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    resized_ = true;
  }

  // --- Scripted runs --------------------------------------------------------

  // What a scripted run compared, and whether it all passed.
  struct Checks {
    std::ostringstream json;
    bool passed = true;
    int number = 0;
  };

  // With `drawn_over`, the host paints over the scene (the skeleton
  // overlay), so the frame must differ from the product instead.
  void Compare(Checks& run, const char* name, bool drawn_over = false) {
    // Frames in flight settle before the captured frame.
    for (int i = 0; i < 4; ++i) (void)Drawn(false);
    FrameResult frame = Drawn(true);
    const kumihimo::Rect bounds = panel_.hidden() ? kumihimo::Rect{} : panel_.bounds("toolbar");
    // The toolbar's pixels, one wider on each side for its edge coverage.
    const auto pixel = [&](float logical, std::uint32_t limit, float offset) {
      const double value = std::floor(static_cast<double>(logical) * scale_ + offset);
      return static_cast<std::uint32_t>(std::clamp(value, 0.0, static_cast<double>(limit)));
    };
    toon_kumihimo::PixelRect excluded;
    if (!panel_.hidden()) {
      excluded.x0 = pixel(bounds.origin.x, extent_.width, -1);
      excluded.y0 = pixel(bounds.origin.y, extent_.height, -1);
      excluded.x1 = pixel(bounds.origin.x + bounds.size.width, extent_.width, 2);
      excluded.y1 = pixel(bounds.origin.y + bounds.size.height, extent_.height, 2);
    }
    const bool bgra = format_ == VK_FORMAT_B8G8R8A8_SRGB;
    const auto comparison = toon_kumihimo::CompareComposite(frame.presented, extent_.width,
        extent_.height, bgra, frame.product, frame.background, scene_pixels_, excluded);
    const std::string file = (std::filesystem::path(arguments_.smoke) /
        (std::to_string(++run.number) + "-" + name + ".ppm")).string();
    toon_kumihimo::WritePpm(file, frame.presented, extent_.width, extent_.height, bgra);
    // One 8-bit step: the GPU blends in float and rounds its sRGB encode.
    const bool ok = comparison.pixels > 0 &&
        (drawn_over ? comparison.max_difference > 1 : comparison.max_difference <= 1);
    run.passed = run.passed && ok;
    std::cout << name << ' ' << extent_.width << 'x' << extent_.height
              << (handoff_ ? " handoff" : " readback") << ": " << comparison.pixels
              << " pixels, " << comparison.exact << " exact, max difference "
              << comparison.max_difference << " at (" << comparison.x << ','
              << comparison.y << ") channel " << comparison.channel
              << (drawn_over ? " (drawn over)" : "") << (ok ? "" : "  FAIL") << '\n';
    run.json << (run.number == 1 ? "" : ",\n") << "    {\"name\": \"" << name
           << "\", \"path\": \"" << (handoff_ ? "handoff" : "readback")
           << "\", \"width\": " << extent_.width << ", \"height\": " << extent_.height
           << ", \"generation\": " << generation_ << ", \"pixels\": " << comparison.pixels
           << ", \"drawn_over\": " << (drawn_over ? "true" : "false")
           << ", \"exact\": " << comparison.exact
           << ", \"max_difference\": " << comparison.max_difference
           << ", \"scene\": [" << scene_pixels_.x0 << ", " << scene_pixels_.y0
           << ", " << scene_pixels_.x1 << ", " << scene_pixels_.y1 << "]"
           << ", \"excluded\": [" << excluded.x0 << ", " << excluded.y0 << ", "
           << excluded.x1 << ", " << excluded.y1 << "], \"image\": \""
           << Escape(file) << "\"}";
  }

  // The middle of a control, in window pixels.
  POINT CenterOf(const char* id) const {
    const auto box = panel_.bounds(id);
    return POINT{static_cast<LONG>((box.origin.x + box.size.width / 2) * scale_),
        static_cast<LONG>((box.origin.y + box.size.height / 2) * scale_)};
  }

  // A native press and release on a control, a rendered frame after each.
  void Click(const char* id) {
    const POINT point = CenterOf(id);
    SendMessageW(window_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(point.x, point.y));
    (void)Drawn(false);
    SendMessageW(window_, WM_LBUTTONUP, 0, MAKELPARAM(point.x, point.y));
    (void)Drawn(false);
  }

  // Wheels a control of the Inspector into view.
  void Reveal(const char* id, int notches) {
    POINT wheel{20, 100};
    ClientToScreen(window_, &wheel);
    const auto inspector = panel_.bounds("inspector");
    for (int step = 0; step < 64; ++step) {
      const auto box = panel_.bounds(id);
      if (box.origin.y >= inspector.origin.y &&
          box.origin.y + box.size.height <= inspector.origin.y + inspector.size.height)
        return;
      SendMessageW(window_, WM_MOUSEWHEEL, MAKEWPARAM(0, notches * WHEEL_DELTA),
          MAKELPARAM(wheel.x, wheel.y));
    }
    throw std::runtime_error(std::string("the inspector did not reveal ") + id);
  }

  // The run's JSON and validation messages, and its exit code.
  int WriteChecks(Checks& run) {
    const auto& handoff = renderer_->handoff_statistics();
    const std::uint32_t validation = host_->messages().count;
    run.passed = run.passed && validation == 0 && host_->validation();
    std::ofstream out(std::filesystem::path(arguments_.smoke) / "smoke.json");
    out << "{\n  \"tool\": \"" TOON_KUMIHIMO_HOST_NAME "\",\n  \"stage\": \"" << Escape(arguments_.stage)
        << "\",\n  \"device\": \"" << Escape(renderer_->statistics().device_name)
        << "\",\n  \"format\": " << format_ << ",\n  \"scale\": " << scale_
        << ",\n  \"validation\": " << (host_->validation() ? "true" : "false")
        << ",\n  \"validation_messages\": " << validation
        << ",\n  \"frames_handed_off\": " << handoff.frames_handed_off
        << ",\n  \"release_waits\": " << handoff.release_waits
        << ",\n  \"slots_created\": " << handoff.slots_created
        << ",\n  \"slots_destroyed\": " << handoff.slots_destroyed
        << ",\n  \"captures\": " << handoff.captures
        << ",\n  \"switch_clicks\": " << switch_clicks_
        << ",\n  \"checks\": [\n" << run.json.str() << "\n  ],\n  \"passed\": "
        << (run.passed ? "true" : "false") << "\n}\n";
    std::cout << "validation messages: " << validation
              << (host_->validation() ? "" : " (validation layer absent)") << '\n';
    if (!host_->messages().first.empty()) std::cout << host_->messages().first << '\n';
    return run.passed ? 0 : 1;
  }

  int Smoke() {
    std::filesystem::create_directories(arguments_.smoke);
    Checks run;
    const auto compare = [&](const char* name, bool drawn_over = false) { Compare(run, name, drawn_over); };
    const auto center = [&](const char* id) { return CenterOf(id); };
    const auto click = [&](const char* id) { Click(id); };
    const auto click_switch = [&] {
      const auto clicks = switch_clicks_;
      click("switch");
      Require(switch_clicks_ == clicks + 1, "the panel's switch did not take a click");
    };

    handoff_ = true;
    compare("handoff");
    const auto initial_camera = camera_->View(1).view;
    click("zoom-in");
    Require(camera_->View(1).view != initial_camera, "the toolbar did not zoom the camera");
    compare("camera-zoomed");
    // Reset shares the same ordinary command through pointer and keyboard input.
    click("reset");
    Require(camera_->View(1).view == initial_camera, "the toolbar did not reset the camera");
    SendMessageW(window_, WM_KEYDOWN, VK_TAB, 0);
    SendMessageW(window_, WM_KEYDOWN, VK_RETURN, 0);
    Require(camera_->View(1).view != initial_camera, "keyboard activation did not zoom");
    SendMessageW(window_, WM_KEYDOWN, 'F', 0);
    Require(camera_->View(1).view == initial_camera, "F did not reset the camera");
    compare("camera-reset");

    SendMessageW(window_, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(20, 100));
    SendMessageW(window_, WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(50, 130));
    SendMessageW(window_, WM_RBUTTONUP, 0, MAKELPARAM(50, 130));
    Require(camera_->View(1).view == initial_camera, "inspector drag leaked to the camera");
    // Drags in the scene move the camera as the native viewport's do.
    const auto drag = [&](UINT down, UINT up, WPARAM held, auto move, const char* failure) {
      const LONG x = static_cast<LONG>((scene_pixels_.x0 + scene_pixels_.x1) / 2);
      const LONG y = static_cast<LONG>((scene_pixels_.y0 + scene_pixels_.y1) / 2);
      auto expected = *camera_;
      move(expected);
      SendMessageW(window_, down, held, MAKELPARAM(x, y));
      SendMessageW(window_, WM_MOUSEMOVE, held, MAKELPARAM(x + 40, y + 10));
      SendMessageW(window_, up, held & MK_SHIFT, MAKELPARAM(x + 40, y + 10));
      Require(camera_->View(1).view == expected.View(1).view &&
                  camera_->View(1).view != initial_camera,
          failure);
      SendMessageW(window_, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
      Require(camera_->View(1).view == expected.View(1).view && GetCapture() != window_,
          "a released drag still moves the camera");
      SendMessageW(window_, WM_KEYDOWN, 'R', 0);
    };
    const auto pan = [&](Toon::viewport::OrbitCamera& camera) {
      camera.Pan(40, 10, static_cast<float>(scene_pixels_.y1 - scene_pixels_.y0));
    };
    drag(WM_LBUTTONDOWN, WM_LBUTTONUP, MK_LBUTTON,
        [](Toon::viewport::OrbitCamera& camera) { camera.Orbit(40, 10); }, "left drag did not orbit");
    drag(WM_LBUTTONDOWN, WM_LBUTTONUP, MK_LBUTTON | MK_SHIFT, pan, "Shift+left drag did not pan");
    drag(WM_MBUTTONDOWN, WM_MBUTTONUP, MK_MBUTTON, pan, "middle drag did not pan");
    drag(WM_RBUTTONDOWN, WM_RBUTTONUP, MK_RBUTTON,
        [](Toon::viewport::OrbitCamera& camera) { camera.Dolly(2); }, "right drag did not dolly");
    Require(camera_->View(1).view == initial_camera, "R did not undo the drags");
    POINT wheel{20, 100};
    ClientToScreen(window_, &wheel);
    SendMessageW(window_, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA),
        MAKELPARAM(wheel.x, wheel.y));
    Require(camera_->View(1).view == initial_camera, "inspector wheel leaked to the camera");
    SendMessageW(window_, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA),
        MAKELPARAM(wheel.x, wheel.y));

    // The Inspector's scrollbar thumb, dragged natively across a rendered
    // frame, moves the Inspector and not the camera.
    const float scrolled = panel_.inspector_scroll();
    const POINT thumb = center("inspector-scrollbar-thumb");
    SendMessageW(window_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(thumb.x, thumb.y));
    SendMessageW(window_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(thumb.x, thumb.y + 12));
    (void)Drawn(false);
    SendMessageW(window_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(thumb.x, thumb.y + 24));
    SendMessageW(window_, WM_LBUTTONUP, 0, MAKELPARAM(thumb.x, thumb.y + 24));
    Require(!panel_.scrolling() && panel_.inspector_scroll() > scrolled,
        "native scrollbar drag did not scroll the inspector and release");
    Require(camera_->View(1).view == initial_camera, "scrollbar drag leaked to the camera");
    SendMessageW(window_, WM_MOUSEWHEEL, MAKEWPARAM(0, 10 * WHEEL_DELTA),
        MAKELPARAM(wheel.x, wheel.y));
    Require(panel_.inspector_scroll() == scrolled, "wheel did not return the inspector to its top");

    const auto sidebar = panel_.sidebar_size();
    const POINT separator = center("workspace-handle");
    SendMessageW(window_, WM_LBUTTONDOWN, MK_LBUTTON,
        MAKELPARAM(separator.x, separator.y));
    SendMessageW(window_, WM_MOUSEMOVE, MK_LBUTTON,
        MAKELPARAM(separator.x - 24, separator.y));
    (void)Drawn(false);
    SendMessageW(window_, WM_MOUSEMOVE, MK_LBUTTON,
        MAKELPARAM(separator.x - 32, separator.y));
    SendMessageW(window_, WM_LBUTTONUP, 0,
        MAKELPARAM(separator.x - 32, separator.y));
    Require(!panel_.resizing() && panel_.sidebar_size() < sidebar,
        "native separator drag did not resize and release");
    compare("sidebar-dragged");
    const std::uint32_t swapchains = panel_state_.swapchain_recreates;
    ResizeClient(arguments_.width * 3 / 4, arguments_.height * 3 / 4);
    const std::uint64_t before = generation_;
    compare("handoff-resized");
    run.passed = run.passed && generation_ != before;
    Require(panel_state_.swapchain_recreates > swapchains, "the resize did not count a new swapchain");
    click_switch();
    Require(!handoff_, "the switch did not select the readback path");
    compare("readback");
    click_switch();
    compare("handoff-again");
    // The MSAA radio recreates the handoff renderer at the chosen count, and
    // the recreated renderer's frames still composite exactly.
    // Controls below the fold are wheeled into view before they are clicked.
    const auto reveal = [&](const char* id, int notches) { Reveal(id, notches); };
    const std::uint32_t initial_samples = samples_;
    const char* other = initial_samples == 1 ? "msaa-option-x4" : "msaa-option-x1";
    reveal(other, -1);
    click(other);
    (void)Drawn(false);
    Require(samples_ != initial_samples && renderer_->statistics().samples == samples_,
        "the MSAA option did not recreate the scene renderer");
    compare("msaa-switched");
    click(("msaa-option-x" + std::to_string(initial_samples)).c_str());
    (void)Drawn(false);
    Require(samples_ == initial_samples && panel_state_.sample_changes == 2,
        "the MSAA option did not restore the sample count, or its changes were not counted");
    compare("msaa-restored");
    // The native viewport's keys choose the count too.
    const auto key = [&](WPARAM code) { SendMessageW(window_, WM_KEYDOWN, code, 0); };
    key(initial_samples == 1 ? '2' : '1');
    (void)Drawn(false);
    Require(samples_ == (initial_samples == 1 ? 2U : 1U), "a digit did not change the MSAA count");
    key(static_cast<WPARAM>('0' + initial_samples));
    (void)Drawn(false);
    Require(samples_ == initial_samples, "a digit did not restore the MSAA count");
    // The checkerboard, 16 pixels a cell from the scene's corner, on both
    // paths; then the scene alone, whose capture is what the window shows.
    reveal("sections-header-background", -1);
    click("sections-header-background");
    reveal("checkerboard", -1);
    click("checkerboard");
    Require(panel_.settings().background.checkerboard, "the checkbox did not select the checkerboard");
    compare("checkerboard");
    key(VK_SPACE);
    compare("checkerboard-readback");
    key(VK_SPACE);
    const float offset = panel_.inspector_scroll();
    const auto pane = scene_pixels_;
    key('O');
    compare("ui-hidden");
    Require(panel_.hidden() && scene_pixels_.x0 == 0 && scene_pixels_.x1 == extent_.width &&
                scene_pixels_.y1 == extent_.height,
        "O did not give the scene the window");
    const FrameResult alone = Drawn(true);
    for (const bool path : {true, false}) {
      handoff_ = path;
      captured_.clear();
      key('P');
      (void)Drawn(false);
      Require(!captured_.empty(), "P did not capture the scene");
      std::ifstream file(captured_, std::ios::binary);
      std::string magic;
      std::uint32_t w = 0, h = 0, limit = 0;
      file >> magic >> w >> h >> limit;
      file.get();
      std::vector<char> rgb(static_cast<std::size_t>(extent_.width) * extent_.height * 3);
      file.read(rgb.data(), static_cast<std::streamsize>(rgb.size()));
      Require(file.good() && magic == "P6" && w == extent_.width && h == extent_.height,
          "the capture is not the scene's image");
      int largest = 0;
      const bool bgra = format_ == VK_FORMAT_B8G8R8A8_SRGB;
      for (std::size_t i = 0; i < rgb.size(); ++i) {
        const std::size_t c = i % 3;
        const int shown = alone.presented[i / 3 * 4 + (bgra ? 2 - c : c)];
        largest = std::max(largest, std::abs(shown - static_cast<std::uint8_t>(rgb[i])));
      }
      Require(largest <= 1, "the capture differs from the window");
      file.close();
      std::filesystem::remove(captured_);
    }
    handoff_ = true;
    const auto view = camera_->View(1).view;
    key('O');
    (void)Drawn(false);
    (void)Drawn(false);
    Require(!panel_.hidden() && panel_.inspector_scroll() == offset && scene_pixels_.x0 == pane.x0 &&
                camera_->View(1).view == view,
        "O did not bring the UI back as it was");
    camera_->Orbit(30, 10);
    key('R');
    Require(camera_->View(1).view == initial_camera, "R did not reset the camera");
    click("checkerboard");
    click("sections-header-background");
    compare("ui-shown");
    // The Shadow views section shows each view's tile, an opaque grey with
    // the casters in it, and is what the renderer draws previews for: on the
    // readback path a note stands in, and closed or hidden it draws none.
    const auto shown = [&](const std::string& id) {
      try {
        return panel_.bounds(id.c_str()).size.height > 0;
      } catch (const std::runtime_error&) {
        return false;
      }
    };
    const auto previewed = [&] {
      (void)Drawn(false);
      const auto count = renderer_->handoff_statistics().shadow_previews;
      (void)Drawn(false);
      return renderer_->handoff_statistics().shadow_previews != count;
    };
    Require(panel_state_.shadow_views > 0 && panel_state_.shadow_tiles.size() == panel_state_.shadow_views,
        "the stage's shadow views were not handed off as previews");
    for (std::uint32_t tile = 0; tile < panel_state_.shadow_views; ++tile) {
      const std::string id = toon_kumihimo::Panel::ShadowSlot(tile);
      reveal(id.c_str(), -1);
      const FrameResult frame = Drawn(true);
      const auto box = Pixels(panel_.bounds(id.c_str()));
      std::array<std::uint32_t, 256> levels{};
      for (std::uint32_t y = box.y0 + 1; y + 1 < box.y1; ++y)
        for (std::uint32_t x = box.x0 + 1; x + 1 < box.x1; ++x) {
          const auto* texel = &frame.presented[(static_cast<std::size_t>(y) * extent_.width + x) * 4];
          Require(texel[0] == texel[1] && texel[1] == texel[2], "a shadow view's tile is not grey");
          ++levels[texel[0]];
        }
      const std::uint32_t pixels = (box.x1 - box.x0 - 2) * (box.y1 - box.y0 - 2);
      Require(levels[255] > 0 && levels[255] < pixels, "a shadow view's tile does not show its casters");
      std::cout << id << ": " << pixels - levels[255] << " of " << pixels << " pixels nearer than the far side\n";
      toon_kumihimo::WritePpm((std::filesystem::path(arguments_.smoke) / (id + ".ppm")).string(),
          frame.presented, extent_.width, extent_.height, format_ == VK_FORMAT_B8G8R8A8_SRGB);
    }
    Require(previewed(), "the open section's previews were not drawn");
    key(VK_SPACE);
    (void)Drawn(false);
    (void)Drawn(false);
    Require(!handoff_ && shown("shadow-note") && !shown(toon_kumihimo::Panel::ShadowSlot(0)),
        "the readback path must say why it shows no shadow views");
    key(VK_SPACE);
    key('O');
    Require(!previewed(), "previews were drawn for a hidden Inspector");
    key('O');
    Require(previewed(), "previews did not come back with the Inspector");
    reveal("sections-header-shadows", 1);
    click("sections-header-shadows");
    Require(!previewed(), "previews were drawn for a closed section");
    click("sections-header-shadows");
    Require(previewed() && shown(toon_kumihimo::Panel::ShadowSlot(0)),
        "previews did not come back with the section");
    // The Animation section's transport: wheel its Step button into view,
    // step to the next time code, which syncs Hydra once, compare that frame,
    // and return to the start.
    Require(playback_.available() && playback_.time() == playback_.start() && !playback_.playing(),
        "the stage must start paused at its first time code");
    const std::uint64_t syncs = scene_->sync_count();
    reveal("animation-step-forward", -1);
    click("animation-step-forward");
    Require(playback_.time() == playback_.start() + 1 && scene_->sync_count() == syncs + 1,
        "Step did not evaluate the next time code");
    compare("animation-stepped");
    click("animation-start");
    Require(playback_.time() == playback_.start() && scene_->sync_count() == syncs + 2,
        "Start did not return to the first time code");
    // Morphs: open the section, choose the skinned mesh, step its first
    // weight from the keyboard, which overrides it without a Hydra sync, and
    // release every override.
    reveal("sections-header-morphs", -1);
    click("sections-header-morphs");
    const auto morphing = std::find_if(snapshot_.meshes.begin(), snapshot_.meshes.end(),
        [](const Toon::MeshSnapshot& mesh) { return mesh.morph_weights && !mesh.morph_weights->empty(); });
    Require(morphing != snapshot_.meshes.end(), "the stage must have a mesh with morph weights");
    const Toon::MeshId morphed = morphing->id;
    const std::string mesh_button = "morph-meshes-item-" + std::to_string(morphed);
    reveal(mesh_button.c_str(), -1);
    click(mesh_button.c_str());
    reveal("morph-weight", -1);
    const float weight_before = (*morphing->morph_weights)[0];
    const std::uint64_t unsynced = scene_->sync_count();
    click("morph-weight");
    SendMessageW(window_, WM_KEYDOWN, weight_before < 0.5F ? VK_RIGHT : VK_LEFT, 0);
    (void)Drawn(false);
    const auto overridden = std::find_if(snapshot_.meshes.begin(), snapshot_.meshes.end(),
        [&](const Toon::MeshSnapshot& mesh) { return mesh.id == morphed; });
    Require(overridden != snapshot_.meshes.end() && overridden->morph_weights_overridden &&
                (*overridden->morph_weights)[0] != weight_before && scene_->sync_count() == unsynced,
        "the weight Slider did not override the morph weight");
    compare("morph-overridden");
    reveal("morph-release-all", 1);
    click("morph-release-all");
    (void)Drawn(false);
    Require(std::none_of(snapshot_.meshes.begin(), snapshot_.meshes.end(),
                [](const Toon::MeshSnapshot& mesh) { return mesh.morph_weights_overridden; }),
        "Release all did not follow the scene again");
    // Materials: the stage's material is not MToon, so choosing it lists
    // its values instead of editing them.
    reveal("sections-header-materials", -1);
    click("sections-header-materials");
    Require(!snapshot_.materials.empty(), "the stage must have a resident material");
    Require(panel_state_.counts.draws > 0 && panel_state_.counts.skinned > 0 &&
                panel_state_.counts.preview_materials == snapshot_.materials.size(),
        "the Draws section did not count the stage's skinned parts and materials");
    Require(panel_state_.draws.opaque > 0 && panel_state_.draws.triangles > 0,
        "the Draws section did not count the scene pass's draws");
    if (renderer_->statistics().gpu_timing) {
      const auto timed = timing_.gpu.back().Summarize();
      Require(timed.count > 0 && timed.mean > 0 &&
                  timing_.gpu[8].Summarize().mean < timed.mean &&
                  std::all_of(timing_.gpu.begin(), timing_.gpu.end(),
                      [&](const auto& series) { return series.Summarize().count == timed.count; }),
          "the GPU table did not time the scene frame's parts");
    }
    const std::string material_button = "materials-item-" + std::to_string(snapshot_.materials.front().id);
    reveal(material_button.c_str(), -1);
    click(material_button.c_str());
    (void)Drawn(false);
    Require(panel_.bounds("material-status").size.width > 0 &&
                panel_.bounds("material-values").size.height > 0,
        "choosing a material did not show its values");
    // Skeleton: open the section, which reads the stage's skeletons, choose
    // the first, draw its bones over the scene, then hide them again, after
    // which the frame composites exactly.
    reveal("sections-header-skeleton", -1);
    click("sections-header-skeleton");
    (void)Drawn(false);
    Require(!skeletons_.empty() && !skeletons_.front().joints.empty(),
        "the open Skeleton section did not read the stage's skeletons");
    const std::string skeleton_row = "skeletons-item-" + skeletons_.front().path;
    reveal(skeleton_row.c_str(), -1);
    click(skeleton_row.c_str());
    // A press on a joint's row highlights it in the scene.
    const std::string joint_row = "joints-item-" + std::to_string(skeletons_.front().joints.size() - 1);
    reveal(joint_row.c_str(), -1);
    click(joint_row.c_str());
    reveal("show-skeleton", 1);
    click("show-skeleton");
    Require(panel_.skeleton_view().show && panel_.skeleton_view().skeleton == skeletons_.front().path &&
                panel_.skeleton_view().joint == skeletons_.front().joints.back().name,
        "the Skeleton section did not highlight the joint and draw the bones");
    compare("skeleton-shown", true);
    click("show-skeleton");
    reveal("sections-header-skeleton", 1);
    click("sections-header-skeleton");
    (void)Drawn(false);
    Require(!panel_.wants_skeletons() && skeletons_.empty(),
        "skeletons are still read with the section closed and the bones hidden");
    compare("skeleton-hidden");
    // Timing: the tables list the host's stages once a refresh has run.
    Require(panel_state_.timing_revision > 0 && timing_.cpu.front().size() > 0,
        "the timing series were not summarized");
    reveal("sections-header-timing", -1);
    click("sections-header-timing");
    Require(panel_.bounds("cpu-timing").size.height > 0 && panel_.bounds("latency-timing").size.height > 0,
        "the Timing section did not show its tables");
    reveal("sections-header-timing", 1);
    click("sections-header-timing");
    reveal("switch", 1);
    const POINT canceled = center("switch");
    const auto clicks = switch_clicks_;
    SendMessageW(window_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(canceled.x, canceled.y));
    ReleaseCapture();
    SendMessageW(window_, WM_LBUTTONUP, 0, MAKELPARAM(canceled.x, canceled.y));
    Require(switch_clicks_ == clicks, "capture loss activated a button");
    // Open File, scripted through the path the dialog's choice takes: the
    // stage opens again as a new scene at its first time code, with a new
    // scene renderer, and a file that does not open keeps it and says why.
    const auto* replaced = scene_.get();
    playback_.Step(1);
    open_path_ = arguments_.stage;
    (void)Drawn(false);
    Require(scene_.get() != replaced && panel_state_.open_error.empty() &&
                playback_.time() == playback_.start() && scene_->sync_count() == 1,
        "Open File did not replace the stage");
    compare("reopened");
    const auto* kept = scene_.get();
    open_path_ = (std::filesystem::path(arguments_.smoke) / "missing.usda").string();
    (void)Drawn(false);
    (void)Drawn(false);
    Require(scene_.get() == kept && !panel_state_.open_error.empty() &&
                panel_.bounds("open-error").size.width > 0,
        "a stage that does not open must keep the scene and show why");

    return WriteChecks(run);
  }

  // The live avatar's scripted run: the transport, both paths, the late read,
  // an MSAA change, a refused override and stages opened while it plays.
  int LiveSmoke() {
    std::filesystem::create_directories(arguments_.smoke);
    Checks run;
    const auto status = [&]() -> const Toon::viewport::AvatarRuntimeStatus& { return avatar_->status(); };
    const bool mmd = status().physics && !status().vrm_session;
    const auto bones = [&] {
      std::vector<Toon::Matrix4> joints;
      for (const auto& mesh : snapshot_.meshes)
        if (mesh.joints) joints.insert(joints.end(), mesh.joints->begin(), mesh.joints->end());
      return joints;
    };
    // Presents until the session has published `results` more.
    const auto play = [&](std::uint64_t results) {
      const auto until = status().published + results;
      const auto limit = Toon::SteadyNanoseconds() + 10'000'000'000;
      while (status().published < until) {
        Require(status().playing, "the session paused: " + status().error);
        Require(Toon::SteadyNanoseconds() < limit, "the session did not advance");
        (void)Drawn(false);
      }
    };
    handoff_ = true;
    (void)Drawn(false);
    Require(!status().playing && scene_->sync_count() == 1 && !playback_.available(),
        "the live avatar must start paused, on its session's time alone");
    Compare(run, "live-paused");
    const auto first = bones();
    Require(!first.empty(), "the avatar has no skinned mesh");

    Click("avatar-play");
    Require(status().playing, "Play did not start the session");
    play(30);
    Require(bones() != first, "the session did not move the avatar");
    Require(renderer_->statistics().latency.late_sample_applied &&
                renderer_->statistics().late_samples_rejected == 0,
        "the renderer did not take the late read");
    Compare(run, "live-playing");
    handoff_ = false;
    play(10);
    Require(renderer_->statistics().latency.late_sample_applied, "the readback path did not take the late read");
    Compare(run, "live-readback");
    handoff_ = true;

    // Paused, frames repeat the held result.
    Click("avatar-play");
    Require(!status().playing, "Pause did not stop the session");
    const auto tick = status().physics_steps;
    const auto held = bones();
    for (int i = 0; i < 8; ++i) (void)Drawn(false);
    Require(status().physics_steps == tick && bones() == held, "the paused session advanced");

    // A renderer created again for another MSAA count takes the late read.
    const std::uint32_t samples = samples_;
    SendMessageW(window_, WM_KEYDOWN, samples == 1 ? '4' : '1', 0);
    (void)Drawn(false);
    (void)Drawn(false);
    Require(samples_ != samples && renderer_->statistics().latency.late_sample_applied,
        "the recreated renderer did not take the late read");
    Compare(run, "live-msaa-switched");
    SendMessageW(window_, WM_KEYDOWN, static_cast<WPARAM>('0' + samples), 0);
    (void)Drawn(false);

    // Overrides are refused while the session owns the values.
    const auto morphing = std::find_if(snapshot_.meshes.begin(), snapshot_.meshes.end(),
        [](const Toon::MeshSnapshot& mesh) {
          return mesh.morph_offsets && !mesh.morph_offsets->empty() && mesh.morph_weights &&
                 !mesh.morph_weights->empty();
        });
    const bool morphs = morphing != snapshot_.meshes.end();
    if (morphs) {
      const std::string row = "morph-meshes-item-" + std::to_string(morphing->id);
      const auto id = morphing->id;
      const std::vector<float> weights = *morphing->morph_weights;
      Reveal("sections-header-morphs", -1);
      Click("sections-header-morphs");
      Reveal(row.c_str(), -1);
      Click(row.c_str());
      Reveal("morph-weight", -1);
      Click("morph-weight");
      SendMessageW(window_, WM_KEYDOWN, weights.front() < 0.5F ? VK_RIGHT : VK_LEFT, 0);
      (void)Drawn(false);
      (void)Drawn(false);
      // The session's own weights carry the override mark, so look at values.
      Require(!panel_state_.open_error.empty() &&
                  std::any_of(snapshot_.meshes.begin(), snapshot_.meshes.end(),
                      [&](const Toon::MeshSnapshot& mesh) {
                        return mesh.id == id && mesh.morph_weights && *mesh.morph_weights == weights;
                      }),
          "an override was not refused while the avatar is live");
      Reveal("sections-header-morphs", 1);
      Click("sections-header-morphs");
    }

    Reveal("avatar-reset", 1);
    const auto resets = status().resets;
    Click("avatar-reset");
    Require(!status().playing && status().resets == resets + 1 && bones() == first,
        "Reset did not return to the first pose, paused");
    Click("avatar-stop");
    // MMD's paused session stands in the stage's own pose already.
    Require(status().stopped && (mmd ? bones() == first : bones() != first),
        "Stop did not show the stage's own pose");
    Compare(run, "live-stopped");
    Click("avatar-play");
    Require(status().playing && !status().stopped, "Play did not start a new session");
    play(10);
    Reveal("avatar-sections-header-avatar-runtime", -1);
    Click("avatar-sections-header-avatar-runtime");
    Require(panel_.bounds("avatar-runtime-status").size.height > 0, "the runtime's section shows nothing");
    if (mmd) {
      Reveal("avatar-physics-sections-header-admission", -1);
      Click("avatar-physics-sections-header-admission");
      Require(panel_.bounds("avatar-admission").size.height > 0, "the admission section shows nothing");
    }

    // Stages that do not open, or that the runtime refuses, keep the scene
    // and the session playing; one that opens gets a session of its own.
    const auto plain = std::filesystem::path(arguments_.smoke) / "no-avatar.usda";
    std::ofstream(plain) << "#usda 1.0\n(\n    defaultPrim = \"World\"\n)\ndef Xform \"World\"\n{\n}\n";
    const auto* kept = avatar_.get();
    for (const auto& path : {std::filesystem::path(arguments_.smoke) / "missing.usda", plain}) {
      panel_state_.open_error.clear();
      open_path_ = path.string();
      (void)Drawn(false);
      Require(avatar_.get() == kept && !panel_state_.open_error.empty(),
          "a refused stage must keep the live avatar and say why");
      play(5);
    }
    const std::uint64_t syncs = scene_->sync_count();
    open_path_ = arguments_.stage;
    (void)Drawn(false);
    Require(avatar_.get() != kept && panel_state_.open_error.empty() && !status().playing,
        "Open File did not start a session for the new stage");
    // The message of the refused stage leaves the Inspector's layout first.
    (void)Drawn(false);
    Reveal("avatar-play", 1);
    Click("avatar-play");
    play(10);
    Compare(run, "live-reopened");
    Require(syncs == 1 && scene_->sync_count() == 1, "the live avatar synced Hydra again");
    Require(status().refused == 0 && status().mismatches.empty() && status().error.empty(),
        "the runtime refused a result: " + status().error);
    std::cout << "live: " << status().joints << " joints, " << status().skins << " skins, "
              << status().physics_steps << " ticks, " << status().late + status().held << " late reads, override "
              << (morphs ? "refused" : "not tried: no morphs") << '\n';
    return WriteChecks(run);
  }

  int Measure() {
    std::ostringstream runs;
    runs << std::setprecision(6);
    bool first = true;
    for (const bool handoff : {false, true}) {
      handoff_ = handoff;
      Series frame;
      Series render;
      Series gpu;
      Series previews;
      Series ui;
      Series scene;
      std::uint64_t previous = 0;
      std::uint64_t bytes = 0;
      for (std::uint32_t i = 0; i < arguments_.warmup + arguments_.frames; ++i) {
        if (i == arguments_.warmup) panel_.Profile(true);
        const FrameResult result = Drawn(false);
        const auto& statistics = renderer_->statistics();
        // A handed-off frame's GPU time is read by the next call.
        const bool timed = statistics.gpu_timing &&
                           statistics.gpu_frame == (handoff ? previous : statistics.latency.frame);
        previous = statistics.latency.frame;
        if (i < arguments_.warmup) continue;
        frame.values.push_back(result.frame_ms);
        ui.values.push_back(result.ui_ms);
        scene.values.push_back(result.scene_ms);
        render.values.push_back(result.render_ms);
        if (timed) {
          gpu.values.push_back(statistics.gpu_frame_ms);
          previews.values.push_back(statistics.gpu.shadow_previews);
        }
        bytes = statistics.readback_bytes;
      }
      const auto& statistics = renderer_->statistics();
      runs << (first ? "" : ",\n") << "    {\"path\": \"" << (handoff ? "handoff" : "readback")
           << "\", \"width\": " << extent_.width << ", \"height\": " << extent_.height
           << ", \"render_width\": " << scene_pixels_.x1 - scene_pixels_.x0
           << ", \"render_height\": " << scene_pixels_.y1 - scene_pixels_.y0
           << ", \"samples\": " << statistics.samples << ", \"frames\": " << arguments_.frames
           << ", \"readback_bytes_per_frame\": " << bytes << ",\n      ";
      frame.Write(runs, "host_frame_ms");
      runs << ",\n      ";
      render.Write(runs, "render_call_ms");
      runs << ",\n      ";
      gpu.Write(runs, "gpu_frame_ms");
      runs << ",\n      ";
      previews.Write(runs, "gpu_shadow_previews_ms");
      runs << ",\n      ";
      ui.Write(runs, "ui_update_ms");
      runs << ",\n      ";
      scene.Write(runs, "scene_ms");
      runs << ",\n      ";
      WriteProfile(runs, panel_.profile());
      panel_.Profile(false);
      runs << '}';
      first = false;
      std::cout << (handoff ? "handoff" : "readback") << ' ' << extent_.width << 'x'
                << extent_.height << ' ' << statistics.samples << "x: frame p50 "
                << frame.Percentile(50) << " ms, render p50 " << render.Percentile(50)
                << " ms, gpu p50 " << gpu.Percentile(50) << " ms, ui p50 " << ui.Percentile(50)
                << " ms, " << bytes << " bytes\n";
    }
    std::ofstream out(arguments_.measure);
    out << std::setprecision(6) << "{\n  \"tool\": \"" TOON_KUMIHIMO_HOST_NAME "\",\n"
        << "  \"stage\": \"" << Escape(arguments_.stage) << "\",\n"
        << "  \"device\": \"" << Escape(renderer_->statistics().device_name) << "\",\n"
        << "  \"driver_version\": \"" << Escape(renderer_->statistics().driver_version)
        << "\",\n  \"validation\": false,\n  \"present_mode\": \""
        << (present_mode_ == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate"
               : present_mode_ == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "fifo")
        << "\",\n"
        << "  \"warmup\": " << arguments_.warmup << ",\n"
        << "  \"sections\": \""
        << (arguments_.sections == toon_kumihimo::Sections::closed ? "closed"
               : arguments_.sections == toon_kumihimo::Sections::open ? "open" : "default")
        << "\",\n"
        << "  \"runs\": [\n" << runs.str() << "\n  ]\n}\n";
    Require(out.good(), "cannot write " + arguments_.measure);
    return 0;
  }

  Arguments arguments_;
  HWND window_ = nullptr;
  std::unique_ptr<toon_lending::Host> host_;
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  VkPhysicalDevice physical_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  VkCommandPool pool_ = VK_NULL_HANDLE;
  VkCommandBuffer commands_ = VK_NULL_HANDLE;
  VkFence fence_ = VK_NULL_HANDLE;
  VkSemaphore acquired_ = VK_NULL_HANDLE;
  VkSemaphore timeline_ = VK_NULL_HANDLE;
  std::uint64_t timeline_value_ = 0;
  std::vector<VkSemaphore> finished_;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  VkPresentModeKHR present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
  VkRenderPass pass_ = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
  VkExtent2D extent_{};
  float scale_ = 1.0F;
  std::vector<VkImage> images_;
  std::vector<VkImageView> views_;
  std::vector<VkFramebuffer> framebuffers_;
  bool submitted_ = false;
  bool resized_ = false;
  bool minimized_ = false;
  bool closed_ = false;
  bool handoff_ = true;
  std::exception_ptr input_error_;
  // The drag that moves the camera, from a press in the scene.
  Toon::viewport::CameraDrag drag_;
  toon_kumihimo::PixelRect scene_pixels_;
  std::uint64_t switch_clicks_ = 0;
  // P was pressed: the next frame drawn is saved, and where the last went.
  bool save_capture_ = false;
  std::filesystem::path captured_;
  std::unique_ptr<toon_kumihimo::Checkerboard> checkerboard_;

  std::unique_ptr<Toon::viewport::HydraScene> scene_;
  // The live avatar of scene_; null without one.
  std::unique_ptr<Avatar> avatar_;
  std::uint64_t avatar_epoch_ = 0;
  // When the Inspector last showed its measurements; zero shows them next.
  std::int64_t measurements_shown_ = 0;
  // The scene's evaluated values, which the Morphs and Materials sections
  // read and the draw list is extracted from.
  Toon::FrameSnapshot snapshot_;
  std::vector<Toon::viewport::SkeletonDebug> skeletons_;
  // The Timing section's series: the last 1024 frames of each host stage.
  static constexpr std::int64_t kTimingRefresh = 250'000'000;  // ns
  // How often the Inspector shows new measurements.
  static constexpr std::int64_t kMeasurementRefresh = 100'000'000;  // ns
  using Names = std::array<std::pair<const char*, const char*>, 10>;
  // Names as short as the native table's: hydra is the edits and the
  // Hydra sync, wait the fence and acquire, glyphs the atlas preparation,
  // present the recording, submit and present.
  static constexpr Names kCpuRows{{{"interval", "interval"}, {"scene", "hydra"},
      {"skeletons", "skeletons"}, {"ui", "ui"}, {"wait", "wait"}, {"overlay", "overlay"},
      {"render", "render"}, {"prepare", "glyphs"}, {"submit", "present"}, {"frame", "frame"}}};
  // OffscreenGpuTimes in the native table's names, transparent shortened to
  // fit the default sidebar; work is the frame without its wait for the
  // slot's consumers.
  static constexpr std::array<std::pair<const char*, const char*>, 13> kGpuRows{{
      {"uploads", "uploads"}, {"shadow", "shadow"}, {"slot-wait", "slot wait"}, {"unlit", "unlit"},
      {"outline", "outline"}, {"opaque", "opaque"}, {"transparent", "transp."},
      {"resolve", "resolve"}, {"scene", "scene"}, {"previews", "previews"}, {"copy", "copy"}, {"work", "work"},
      {"frame", "frame"}}};
  static constexpr std::array<std::pair<const char*, const char*>, 4> kLatencyRows{{
      {"pose", "pose"}, {"morph", "morph"}, {"material", "material"}, {"shadow", "shadow fit"}}};
  struct Timing {
    std::vector<Toon::viewport::Series> cpu = Make(kCpuRows.size());
    std::vector<Toon::viewport::Series> gpu = Make(kGpuRows.size());
    std::vector<Toon::viewport::Series> latency = Make(kLatencyRows.size());
    std::uint64_t gpu_frame = 0;
    std::int64_t refreshed = 0;
    static std::vector<Toon::viewport::Series> Make(std::size_t count) {
      return std::vector<Toon::viewport::Series>(count, Toon::viewport::Series(1024));
    }
  } timing_;
  std::int64_t last_start_ = 0;
  // A stage to open after the frame in flight, and whether the Open File
  // dialog was asked for.
  std::optional<std::string> open_path_;
  bool choose_stage_ = false;
  wchar_t high_surrogate_ = 0;
  Toon::viewport::Playback playback_;
  std::int64_t playback_clock_ = 0;
  double synced_time_ = 0;
  std::unique_ptr<Toon::viewport::OrbitCamera> camera_;
  Toon::DrawList draws_;
  std::unique_ptr<Toon::HandoffRenderer> renderer_;
  std::uint32_t samples_ = 4;  // What renderer_ was created with.
  Toon::ColorProduct color_;
  Toon::DepthProduct depth_;
  std::uint64_t generation_ = 0;
  std::uint32_t handoff_width_ = 0;
  std::uint32_t handoff_height_ = 0;
  std::map<std::pair<std::uint64_t, std::uint32_t>, SlotHandle> slot_handles_;

  std::vector<std::uint32_t> kumihimo_vertex_;
  std::vector<std::uint32_t> kumihimo_fragment_;
  std::vector<std::uint32_t> kumihimo_image_;
  std::vector<std::uint32_t> kumihimo_batch_;
  std::unique_ptr<kumihimo::VulkanRenderer> kumihimo_;
  std::uint64_t kumihimo_frame_ = 0;
  std::uint64_t next_handle_ = 1;
  Upload upload_;
  std::vector<AtlasPage> atlas_;
  VkSampler atlas_sampler_ = VK_NULL_HANDLE;
  Readback readback_;
  toon_kumihimo::Panel panel_;
  toon_kumihimo::PanelState panel_state_;
};

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (app == nullptr) return DefWindowProcW(window, message, wparam, lparam);
  return app->Message(message, wparam, lparam);
}

} // namespace

int main(int argc, char** argv) {
  // The Open File dialog is a COM object of a single-threaded apartment.
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  struct ComScope {
    bool initialized;
    ~ComScope() { if (initialized) CoUninitialize(); }
  } com_scope{SUCCEEDED(com)};
  try {
    const Arguments arguments = Parse(argc, argv);
    App app(arguments);
    app.Initialize();
    return app.Run();
  } catch (const toon_lending::Skip& skip) {
    std::cout << "SKIP: " << skip.what() << '\n';
    return kSkip;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
