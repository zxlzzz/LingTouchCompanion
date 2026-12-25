#include "lingtouch/modules.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace lingtouch {
namespace {

using Regions = Result<std::vector<TextRegion>>;

struct Crop {
  int left, top, right, bottom;
};

Tensor image_tensor(const RgbaImage& image, Crop crop, int width, int height,
                    int content_width, int content_height, int left, int top, bool detector) {
  const int area = width * height;
  std::vector<float> values(size_t(area) * 3);
  constexpr float mean[] = {.485f, .456f, .406f};
  constexpr float stddev[] = {.229f, .224f, .225f};
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const bool inside = x >= left && x < left+content_width && y >= top && y < top+content_height;
      for (int c = 0; c < 3; ++c) {
        float value = detector ? 114.f : 127.5f;
        if (inside) {
          const double sx = std::clamp(crop.left+(x-left+.5)*(crop.right-crop.left)/content_width-.5,
                                       double(crop.left),double(crop.right-1));
          const double sy = std::clamp(crop.top+(y-top+.5)*(crop.bottom-crop.top)/content_height-.5,
                                       double(crop.top),double(crop.bottom-1));
          const int ix = int(sx), iy = int(sy);
          const int nx = std::min(ix+1,crop.right-1), ny = std::min(iy+1,crop.bottom-1);
          auto pixel = [&](int px,int py) { return image.data[(size_t(py)*image.width+px)*4+2-c]; };
          const double u = sx-ix, v = sy-iy;
          value = float((pixel(ix,iy)*(1-u)+pixel(nx,iy)*u)*(1-v) +
                        (pixel(ix,ny)*(1-u)+pixel(nx,ny)*u)*v);
        }
        values[c*area+y*width+x] = detector ? (value/255-mean[c])/stddev[c] : value/127.5f-1;
      }
    }
  }
  Tensor tensor;
  tensor.shape = {1,3,height,width};
  tensor.data.resize(values.size()*sizeof(float));
  std::memcpy(tensor.data.data(),values.data(),tensor.data.size());
  return tensor;
}

Result<TensorSpec> image_input(const InferenceBackend& model) {
  auto specs = model.input_specs();
  if (!specs) return Result<TensorSpec>::failure(specs.error());
  if (specs.value().size()!=1) return Result<TensorSpec>::failure("OCR expected one input");
  const auto& spec = specs.value().front();
  const auto& s = spec.shape;
  if (spec.type!=TensorType::kFloat32 || s.size()!=4 || (s[0]!=1 && s[0]!=-1) ||
      s[1]!=3 || (s[2]!=-1 && (s[2]<1 || s[2]>2048)) ||
      (s[3]!=-1 && (s[3]<1 || s[3]>2048)))
    return Result<TensorSpec>::failure("OCR expected float32 NCHW image input");
  return Result<TensorSpec>::success(spec);
}

Result<Tensor> infer(InferenceBackend& model, Tensor input, const TensorSpec& spec) {
  input.name=spec.name;
  auto result = model.run({std::move(input)});
  if (!result) return Result<Tensor>::failure(result.error());
  if (result.value().size()!=1 || result.value().front().type!=TensorType::kFloat32)
    return Result<Tensor>::failure("OCR expected one float32 output");
  return Result<Tensor>::success(std::move(result.value().front()));
}

class NativeTextReader final : public TextReader {
 public:
  explicit NativeTextReader(InferenceBackendFactory factory) : factory_(std::move(factory)) {}

  Status load(const std::string& model_dir) override {
    stop();
    const auto dir = std::filesystem::path(model_dir);
    std::ifstream manifest(dir/"ocr_models.tsv");
    std::string det_file, rec_file, dict_file;
    if (!(manifest >> det_file >> rec_file >> dict_file)) return Status::failure("Missing OCR model manifest");
    std::ifstream vocabulary(dir/dict_file);
    std::vector<std::string> dict;
    for (std::string line; std::getline(vocabulary,line);) {
      if (!line.empty() && line.back()=='\r') line.pop_back();
      dict.push_back(std::move(line));
    }
    if (dict.size()<2 || !dict.front().empty()) return Status::failure("Invalid OCR dictionary");
    auto det = factory_ ? factory_() : nullptr;
    auto rec = factory_ ? factory_() : nullptr;
    if (!det || !rec) return Status::failure("Missing OCR inference backend");
    auto status = det->load((dir/det_file).string(),{});
    if (!status) return status;
    status = rec->load((dir/rec_file).string(),{});
    if (!status) return status;
    auto det_input = image_input(*det), rec_input = image_input(*rec);
    if (!det_input) return Status::failure(det_input.error());
    if (!rec_input) return Status::failure(rec_input.error());
    det_spec_ = det_input.value();
    rec_spec_ = rec_input.value();
    dictionary_ = std::move(dict);
    detector_ = std::move(det);
    recognizer_ = std::move(rec);
    return Status::success();
  }

  Regions read(const RgbaImage& image) override {
    if (!detector_ || !recognizer_) return Regions::failure("OCR models are not loaded");
    const int w = image.width, h = image.height;
    if (w<=0 || h<=0 || image.data.size()!=size_t(w)*h*4)
      return Regions::failure("Invalid OCR image");
    const double shrink = std::min(1.,960./std::max(w,h));
    auto rounded = [&](int n) { return 32*std::max(1,int(std::lround(n*shrink/32))); };
    const int tw = det_spec_.shape[3]>0 ? int(det_spec_.shape[3]) : rounded(w);
    const int th = det_spec_.shape[2]>0 ? int(det_spec_.shape[2]) : rounded(h);
    const double scale = std::min(double(tw)/w,double(th)/h);
    const int rw = std::max(1,int(std::lround(w*scale))), rh = std::max(1,int(std::lround(h*scale)));
    const int dx = (tw-rw)/2, dy = (th-rh)/2;
    auto output = infer(*detector_,image_tensor(image,{0,0,w,h},tw,th,rw,rh,dx,dy,true),det_spec_);
    if (!output) return Regions::failure(output.error());
    const auto& mask = output.value();
    if (mask.shape!=std::vector<int64_t>{1,1,th,tw} || mask.data.size()!=size_t(th)*tw*sizeof(float))
      return Regions::failure("Unexpected OCR mask shape");
    std::vector<float> values(size_t(th)*tw);
    std::memcpy(values.data(),mask.data.data(),mask.data.size());
    std::vector<TextRegion> results;
    int top=-1, left=tw, right=-1;
    for (int y=dy; y<=dy+rh; ++y) {
      bool active=false;
      if (y<dy+rh) for (int x=dx; x<dx+rw; ++x) {
        if (values[y*tw+x]>.3f) { active=true; left=std::min(left,x); right=std::max(right,x); }
      }
      if (active && top<0) top=y;
      if (active || top<0) continue;
      const int margin=(y-top)/2;
      const Crop box{
        std::clamp(int(std::floor(double(left-margin-dx)*w/rw)),0,w),
        std::clamp(int(std::floor(double(top-margin-dy)*h/rh)),0,h),
        std::clamp(int(std::ceil(double(right+margin+1-dx)*w/rw)),0,w),
        std::clamp(int(std::ceil(double(y+margin-dy)*h/rh)),0,h)};
      top=-1; left=tw; right=-1;
      if (margin<2 || box.right-box.left<2 || box.bottom-box.top<2) continue;
      auto line = recognize(image,box);
      if (!line) return Regions::failure(line.error());
      if (!line.value().text.empty()) results.push_back(std::move(line.value()));
    }
    return Regions::success(std::move(results));
  }

  void stop() override {
    detector_.reset();
    recognizer_.reset();
    dictionary_.clear();
  }

 private:
  Result<TextRegion> recognize(const RgbaImage& image, Crop box) {
    const int h = rec_spec_.shape[2]>0 ? int(rec_spec_.shape[2]) : 48;
    const int natural = std::max(1,int(std::lround(double(h)*(box.right-box.left)/(box.bottom-box.top))));
    const int w = rec_spec_.shape[3]>0 ? int(rec_spec_.shape[3]) : std::clamp(natural,32,1280);
    auto output = infer(*recognizer_,image_tensor(image,box,w,h,std::min(natural,w),h,0,0,false),rec_spec_);
    using Line = Result<TextRegion>;
    if (!output) return Line::failure(output.error());
    const auto& tensor = output.value();
    const auto& shape = tensor.shape;
    const size_t n = dictionary_.size();
    if (shape.size()!=3 || shape[0]!=1 || shape[1]<=0 || shape[2]!=int64_t(n) ||
        tensor.data.size()%sizeof(float)!=0 ||
        tensor.data.size()/sizeof(float)%n!=0 || tensor.data.size()/sizeof(float)/n!=size_t(shape[1]))
      return Line::failure("Unexpected OCR recognizer shape");
    std::vector<float> scores(tensor.data.size()/sizeof(float));
    std::memcpy(scores.data(),tensor.data.data(),tensor.data.size());
    size_t last=0, count=0;
    double sum=0;
    TextRegion region;
    for (size_t offset=0; offset<scores.size(); offset+=n) {
      const auto row=scores.begin()+offset;
      const auto best=std::max_element(row,row+n);
      const size_t index=best-row;
      if (index && index!=last) {
        if (!std::isfinite(*best) || *best<0 || *best>1) return Line::failure("Invalid OCR confidence");
        region.text+=dictionary_[index];
        sum+=*best;
        ++count;
      }
      last=index;
    }
    if (!count || sum/count<.5) return Line::success({});
    region.confidence=sum/count;
    region.x=double(box.left)/image.width;
    region.y=double(box.top)/image.height;
    region.width=double(box.right-box.left)/image.width;
    region.height=double(box.bottom-box.top)/image.height;
    return Line::success(std::move(region));
  }

  InferenceBackendFactory factory_;
  std::unique_ptr<InferenceBackend> detector_, recognizer_;
  TensorSpec det_spec_, rec_spec_;
  std::vector<std::string> dictionary_;
};

}  // namespace

std::unique_ptr<TextReader> make_text_reader(InferenceBackendFactory factory) {
  return std::make_unique<NativeTextReader>(std::move(factory));
}

}  // namespace lingtouch
