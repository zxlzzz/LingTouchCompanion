// 接口头文件能在主机上单独编过、用法和注释说的一致。只编译和用数据类型，不调还没实现的工厂函数。
#include <type_traits>

#include "lingtouch/agent/agent.h"
#include "lingtouch/agent/speech.h"
#include "lingtouch/modules.h"
#include "lingtouch/session.h"
#include "test_harness.h"

using namespace lingtouch;

LT_TEST(interface_types_have_safe_defaults) {
  UserCommand c;
  LT_CHECK(c.kind == UserCommand::Kind::kHandleButton);
  LT_CHECK(c.target.empty());
  FindUpdate f;
  LT_CHECK(f.state == FindState::kNotSeen);
  for (Dot d : f.close_view) LT_CHECK(d == Dot::kFlat);
  RgbaImage img;
  LT_CHECK(img.width == 0 && img.height == 0 && img.data.empty());
  FindDiagnostics diag;
  LT_CHECK(diag.model.empty() && diag.detail.empty() && diag.score == 0 && !diag.confirmed && diag.infer_ms == 0);
  using MakeFindView = std::unique_ptr<FindView> (*)(const Config&, InferenceBackendFactory);
  static_assert(std::is_same_v<decltype(&make_find_view), MakeFindView>);
  using QuerySpecs = Result<std::vector<TensorSpec>> (InferenceBackend::*)() const;
  static_assert(std::is_same_v<decltype(&InferenceBackend::input_specs), QuerySpecs>);
  static_assert(std::is_same_v<decltype(&InferenceBackend::output_specs), QuerySpecs>);
  TensorSpec spec{"images", TensorType::kFloat32, {1, 3, -1, -1}};
  LT_CHECK(spec.shape[2] == -1 && spec.shape[3] == -1);
  using MakeTextReader = std::unique_ptr<TextReader> (*)(InferenceBackendFactory);
  using ReadText = Result<std::vector<TextRegion>> (TextReader::*)(const RgbaImage&);
  static_assert(std::is_same_v<decltype(&make_text_reader), MakeTextReader>);
  static_assert(std::is_same_v<decltype(&TextReader::read), ReadText>);
  TextRegion region;
  LT_CHECK(region.text.empty() && region.confidence == 0);
  LT_CHECK(region.x == 0 && region.y == 0 && region.width == 0 && region.height == 0);
  HeightGrid h;
  LT_CHECK(h.status == GridStatus::kNoFrame);
  for (CellState s : h.cells) LT_CHECK(s == CellState::kUnknown);
  HandleFrame frame;
  for (Dot d : frame.main) LT_CHECK(d == Dot::kFlat);
  for (Dot d : frame.signal) LT_CHECK(d == Dot::kFlat);
  agent::AgentReply r;
  r.commands.push_back(UserCommand{UserCommand::Kind::kFind, "杯子"});
  LT_CHECK(r.commands.size() == 1 && r.commands[0].target == "杯子");
  LT_CHECK(kHeightTopM == 2.4);
}

LT_TEST_MAIN()
