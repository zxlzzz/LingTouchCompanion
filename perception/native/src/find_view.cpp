#include "lingtouch/modules.h"
#include "lingtouch/find_range.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace lingtouch {
namespace {
struct Model {
  std::string id, filename, layout;
  int width, height;
  std::vector<std::string> labels;
  std::vector<double> thresholds;
};

class NativeFindView final : public FindView {
 public:
  NativeFindView(const Config& config, InferenceBackendFactory factory)
      : config_(config), factory_(std::move(factory)) {}

  Status load(const std::string& directory) override {
    std::ifstream manifest(std::filesystem::path(directory) / "find_models.tsv");
    std::vector<Model> models;
    std::map<std::string, std::pair<size_t, size_t>> routes;
    std::string id;
    while (manifest >> id) {
      Model m{};
      m.id = id;
      std::string labels;
      if (!(manifest >> m.filename >> m.layout >> m.width >> m.height >> labels) ||
          (m.layout != "NCHW" && m.layout != "NHWC") ||
          m.width < 1 || m.height < 1 || m.width > 4096 || m.height > 4096) {
        return Status::failure("Invalid find model manifest");
      }
      const auto path = std::filesystem::path(directory);
      std::ifstream weight(path / m.filename, std::ios::binary);
      std::ifstream vocabulary(path / labels);
      if (!weight || !vocabulary) return Status::failure("Missing find model resource");
      std::string line;
      while (std::getline(vocabulary, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto tab = line.rfind('\t');
        if (tab == std::string::npos || tab == 0) return Status::failure("Invalid vocabulary row");
        std::istringstream threshold(line.substr(tab + 1));
        double value;
        if (!(threshold >> value) || !(value > 0 && value <= 1)) {
          return Status::failure("Invalid detection threshold");
        }
        const auto label = line.substr(0, tab);
        if (label != "-") routes.emplace(label, std::make_pair(models.size(), m.labels.size()));
        m.labels.push_back(label);
        m.thresholds.push_back(value);
      }
      if (m.labels.empty()) return Status::failure("Empty vocabulary");
      models.push_back(std::move(m));
    }
    if (models.empty()) return Status::failure("Missing find_models.tsv");
    stop();
    directory_ = directory;
    models_ = std::move(models);
    routes_ = std::move(routes);
    return Status::success();
  }

  std::vector<std::string> supported_targets() const override {
    std::vector<std::string> names;
    for (const auto& entry : routes_) names.push_back(entry.first);
    return names;
  }

  Status start(const std::string& target) override {
    auto route = routes_.find(target);
    if (route == routes_.end()) return Status::failure("Unsupported target: " + target);
    if (target_ != target) reset();
    if (model_ != route->second.first) backend_.reset();
    target_ = target;
    model_ = route->second.first;
    label_ = route->second.second;
    return Status::success();
  }

  void reset() override { previous_.reset(); }
  void stop() override {
    target_.clear();
    reset();
    backend_.reset();
  }

  Result<FindUpdate> process(const FrameBundle& frame, const RgbaImage& color,
                             const GroundEstimate& ground, FindDiagnostics* diagnostic) override {
    using Output = Result<FindUpdate>;
    FindDiagnostics ignored;
    auto& diag = diagnostic ? *diagnostic : ignored;
    diag = {};
    if (target_.empty()) return Output::failure("Find session has not started");
    if (!frame.color || !frame.calibration || color.width <= 0 || color.height <= 0 ||
        color.width != frame.color->resolution.width ||
        color.height != frame.color->resolution.height ||
        color.data.size() != size_t(color.width) * color.height * 4) {
      reset();
      return Output::failure("Invalid color frame or missing calibration");
    }
    const auto& model = models_[model_];
    if (!backend_) {
      auto backend = factory_ ? factory_() : nullptr;
      if (!backend) return Output::failure("No inference backend");
      auto loaded = backend->load((std::filesystem::path(directory_) / model.filename).string(), {});
      if (!loaded) return Output::failure(loaded.message);
      backend_ = std::move(backend);
    }
    const double scale = std::min(double(model.width) / color.width, double(model.height) / color.height);
    const double dx = (model.width - color.width * scale) / 2;
    const double dy = (model.height - color.height * scale) / 2;
    const size_t area = size_t(model.width) * model.height;
    std::vector<float> pixels(area * 3);
    const bool planar = model.layout == "NCHW";
    for (int y = 0; y < model.height; ++y) {
      const int sy = int(std::floor((y + 0.5 - dy) / scale));
      for (int x = 0; x < model.width; ++x) {
        const int sx = int(std::floor((x + 0.5 - dx) / scale));
        const bool inside = sx >= 0 && sx < color.width && sy >= 0 && sy < color.height;
        const size_t k = size_t(y) * model.width + x;
        for (size_t c = 0; c < 3; ++c) {
          pixels[planar ? c * area + k : k * 3 + c] =
              (inside ? color.data[(size_t(sy) * color.width + sx) * 4 + c] : 114) / 255.0f;
        }
      }
    }
    Tensor input;
    input.shape = planar ? std::vector<int64_t>{1, 3, model.height, model.width}
                         : std::vector<int64_t>{1, model.height, model.width, 3};
    input.data.resize(pixels.size() * sizeof(float));
    std::memcpy(input.data.data(), pixels.data(), input.data.size());
    const auto begin = std::chrono::steady_clock::now();
    auto result = backend_->run({std::move(input)});
    diag.model = model.id;
    diag.infer_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (!result || result.value().size() != 1) {
      reset();
      return Output::failure(result ? "Expected one detector output" : result.error());
    }
    const auto& out = result.value()[0];
    const size_t channels = model.labels.size() + 4;
    if (out.type != TensorType::kFloat32 || out.shape.size() != 3 || out.shape[0] != 1 ||
        out.shape[1] != int64_t(channels) || out.shape[2] <= 0 ||
        size_t(out.shape[2]) != out.data.size() / (channels * sizeof(float)) ||
        out.data.size() % (channels * sizeof(float)) != 0) {
      reset();
      return Output::failure("Unexpected detector output shape");
    }
    const size_t count = size_t(out.shape[2]);
    auto value = [&](size_t channel, size_t i) {
      float score;
      std::memcpy(&score, out.data.data() + (channel * count + i) * sizeof(float), sizeof(float));
      return double(score);
    };
    std::optional<finding::Box> box;
    for (size_t i = 0; i < count; ++i) {
      const double score = value(label_ + 4, i);
      finding::Box b{(value(0, i) - dx) / (scale * color.width),
                     (value(1, i) - dy) / (scale * color.height),
                     value(2, i) / (scale * color.width), value(3, i) / (scale * color.height)};
      if (!(b.x >= 0 && b.x < 1 && b.y >= 0 && b.y < 1 && b.w > 0 && b.h > 0 &&
            std::isfinite(b.w) && std::isfinite(b.h) && score >= 0 && score <= 1)) continue;
      if (score >= model.thresholds[label_] && score >= diag.score) box = b;
      diag.score = std::max(diag.score, score);
    }
    diag.candidate = box.has_value();
    if (box) {
      // YOLO emits center coordinates, not the top-left corner.
      diag.center_x = box->x;
      diag.center_y = box->y;
      diag.box_w = box->w;
      diag.box_h = box->h;
    }
    FindUpdate update;
    update.target = target_;
    update.capture_time_ns = frame.depth.capture_time_ns;
    if (box && previous_ && update.capture_time_ns > previous_time_) {
      const auto& a = *previous_;
      const auto& b = *box;
      diag.confirmed = std::abs(a.x - b.x) <= std::min(0.14, 0.6 * std::min(a.w, b.w)) &&
                       std::abs(a.y - b.y) <= std::min(0.14, 0.6 * std::min(a.h, b.h)) &&
                       std::max(a.w, b.w) <= 2 * std::min(a.w, b.w) &&
                       std::max(a.h, b.h) <= 2 * std::min(a.h, b.h);
    }
    previous_ = box;
    previous_time_ = update.capture_time_ns;
    if (!diag.confirmed) {
      diag.detail = box ? "候选待确认" : "未找到";
      return Output::success(update);
    }
    update.state = FindState::kDetected;
    finding::Hit hit{};
    if (!finding::sample(frame, *box, hit)) {
      diag.detail = "深度不可靠";
      return Output::success(update);
    }
    diag.depth_valid = true;
    if (!finding::horizontal(hit, ground, update)) {
      diag.detail = "地面参考不可用";
      return Output::success(update);
    }
    diag.ground_valid = true;
    if (config_.depth.image_mirrored) update.bearing_deg = -update.bearing_deg;
    update.state = FindState::kLocated;
    // A reliable position alone does not establish a near-field silhouette.
    return Output::success(update);
  }

 private:
  Config config_;
  InferenceBackendFactory factory_;
  std::vector<Model> models_;
  std::map<std::string, std::pair<size_t, size_t>> routes_;
  std::string directory_, target_;
  size_t model_ = 0, label_ = 0;
  std::unique_ptr<InferenceBackend> backend_;
  std::optional<finding::Box> previous_;
  int64_t previous_time_ = 0;
};
}  // namespace

std::unique_ptr<FindView> make_find_view(const Config& config, InferenceBackendFactory factory) {
  return std::make_unique<NativeFindView>(config, std::move(factory));
}
}  // namespace lingtouch
