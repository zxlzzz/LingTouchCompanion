// 对话 agent 接口（本次只定接口）。语言模型接口在 core 的 lingtouch/inference.h（与 SpatialLM 共用）。
//
// 用的一方：App 外壳。识别出用户说的一句话 → respond() → speech 交 Session::say()，
//           commands 逐条交 Session::submit()（core/include/lingtouch/session.h）。
// 实现的一方：写 make_agent()，放 agent/native/src/。
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "lingtouch/result.h"
#include "lingtouch/session.h"

namespace lingtouch {
namespace agent {

struct AgentTurn {
  std::string user_text;
  // 由核心提供的当前状态摘要，例如设备连接、栅格状态；不填编造的值
  std::string context;
};

struct AgentReply {
  std::string speech;                  // 要说给用户听的话；没有就留空
  std::vector<UserCommand> commands;   // 这句话里的指令，能做的只有 UserCommand 里那几种；没有就留空
};

class Agent {
 public:
  virtual ~Agent() = default;
  // 模型目录由 App 给；不用模型的实现直接返回成功
  virtual Status load(const std::string& model_dir) = 0;
  virtual Result<AgentReply> respond(const AgentTurn& turn) = 0;
};

// 实现的一方要写的
std::unique_ptr<Agent> make_agent();

}  // namespace agent
}  // namespace lingtouch
