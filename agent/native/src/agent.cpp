#include "lingtouch/agent/agent.h"

#include <algorithm>
#include <initializer_list>
#include <string_view>
#include <utility>

namespace lingtouch::agent {
namespace {
using Kind = UserCommand::Kind;

bool starts(const std::string& text, std::string_view word) {
  return text.size() >= word.size() && text.compare(0, word.size(), word) == 0;
}
bool ends(const std::string& text, std::string_view word) {
  return text.size() >= word.size() && text.compare(text.size()-word.size(), word.size(), word) == 0;
}
bool one_of(const std::string& text, std::initializer_list<std::string_view> words) {
  for (const auto word : words) if (text == word) return true;
  return false;
}
void replace_all(std::string& text, const std::string& from, const std::string& to) {
  size_t at = 0;
  while ((at = text.find(from, at)) != std::string::npos) { text.replace(at, from.size(), to); at += to.size(); }
}
std::string normalize(std::string text) {
  text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char c) { return c <= 0x20; }), text.end());
  for (const auto* punctuation : {"。", "！", "？", "!", "?"}) replace_all(text, punctuation, "|");
  replace_all(text,"　","");
  return text;
}
std::string polite(std::string text) {
  for (int i=0;i<5;++i) {
    bool removed=false;
    for (const auto* prefix : {"能不能帮我", "可以帮我", "麻烦你帮我", "请帮我", "麻烦你", "能帮我", "帮我", "请你", "麻烦", "我想要", "我想", "我要", "给我", "请"}) {
      if (starts(text,prefix)) { text.erase(0,std::string_view(prefix).size()); removed=true; break; }
    }
    if (!removed) break;
  }
  for (int i=0;i<3;++i) {
    bool removed=false;
    for (const auto* suffix : {"好不好", "可以吗", "好吗", "谢谢", "一下吧", "吧", "呢", "吗"}) {
      if (ends(text,suffix)) { text.resize(text.size()-std::string_view(suffix).size()); removed=true; break; }
    }
    if (!removed) break;
  }
  return text;
}

struct Parsed { std::optional<UserCommand> command; std::string clarification; };
Parsed parse(std::string text) {
  text = polite(std::move(text));
  // 取消优先于肯定；否定切换只是保持当前模式，不擅自生成相反指令。
  if (one_of(text,{"不找了","别找了","停止找东西","停止寻找","停止寻物","停止找","取消寻找","取消寻物","取消找东西","结束寻找","结束寻物","不找","别找","算了"}))
    return {UserCommand{Kind::kStopFind,{}},{}};
  for (const auto* prefix : {"不要找", "不用找", "别找", "不需要找"})
    if (starts(text,prefix)) return {UserCommand{Kind::kStopFind,{}},{}};
  if (one_of(text,{"不用对准了","不用对准楼梯了","停止对准","取消对准","结束对准","不对准了","不用对准","别对准了","停止对准楼梯","取消楼梯对准"}))
    return {UserCommand{Kind::kStopAlignStairs,{}},{}};
  for (const auto* prefix : {"不要", "不用", "先别", "别", "暂时不要", "先不要", "不需要"})
    if (starts(text,prefix)) return {{},"好的，保持当前任务"};
  if (one_of(text,{"切到出行图","切换到出行图","切换出行图","显示出行图","打开出行图","回到出行图","出行图","切到出行模式","恢复出行图","看一下出行图"}))
    return {UserCommand{Kind::kShowTravel,{}},{}};
  if (one_of(text,{"切到高度图","切换到高度图","切换高度图","显示高度图","打开高度图","高度图","看看高度","看高度","看一下高度","看一下高低","看看高低","切到高度模式"}))
    return {UserCommand{Kind::kShowHeight,{}},{}};
  if (one_of(text,{"对准楼梯","对齐楼梯","正对楼梯","开始对准楼梯","帮忙对准楼梯","楼梯对准","调整方向对准楼梯"}))
    return {UserCommand{Kind::kAlignStairs,{}},{}};
  if (one_of(text,{"前面有什么","前方有什么","前面有啥","前方有啥","看看前面有什么","看一下前面有什么","说一下前面有什么","描述前方","描述一下前方","看看前面","看一下前面","前面有障碍","前方有障碍","告诉我前面有什么","知道前面有什么"}))
    return {UserCommand{Kind::kDescribeAhead,{}},{}};
  // 完整重播句式允许“再/在”同音及次数词口吃，不全局改字或改寻物目标。
  if (one_of(text,{"再说一遍","在说一遍","再说一次","在说一次","再说一遍一遍","在说一遍一遍","再说一次一次","重复一下","重复一遍","再重复一遍","刚才没听清","没听清","再播报一次","重复刚才的话","重播"}))
    return {UserCommand{Kind::kRepeat,{}},{}};
  if (one_of(text,{"求助","帮助","帮帮我","我需要帮助","怎么用","你能做什么","你都能做什么","你能干什么","能做什么","有什么功能","使用帮助"}))
    return {UserCommand{Kind::kHelp,{}},{}};

  std::string target;
  for (const auto* prefix : {"寻找一下", "寻找", "找一下", "找找", "找"}) {
    if (starts(text,prefix)) { target=text.substr(std::string_view(prefix).size()); break; }
  }
  if (target.empty()) {
    for (const auto* suffix : {"在哪里", "在哪儿", "在哪"}) if (ends(text,suffix)) {
      target=text.substr(0,text.size()-std::string_view(suffix).size());
      for (const auto* prefix : {"看看", "看一下", "看", "告诉我"})
        if (starts(target,prefix)) { target.erase(0,std::string_view(prefix).size()); break; }
      break;
    }
  }
  if (!target.empty()) {
    if (ends(target,"一下")) target.resize(target.size()-std::string_view("一下").size());
    for(const auto* conflict:{"不要","不用","不找","别找","切到","然后","再说"})
      if(target.find(conflict)!=std::string::npos)return {{},"这句话里有多个要求，请分开说"};
    if (target.size()>192 || one_of(target,{"东西","那个","它","什么","一下"}) || starts(target,"不到") || starts(target,"不着"))
      return {{},"请说出要找的具体物品"};
    return {UserCommand{Kind::kFind,std::move(target)},{}};
  }
  if (one_of(text,{"找","寻找","找一下","找东西"})) return {{},"请说出要找的具体物品"};
  return {{},"没有听懂这条指令，可以说帮我找杯子，或说帮助了解功能"};
}

class RuleAgent final : public Agent {
 public:
  Status load(const std::string&) override { return Status::success(); }
  Result<AgentReply> respond(const AgentTurn& turn) override {
    AgentReply reply;
    if (turn.user_text.size()>4096) return Result<AgentReply>::failure("语句过长，请分开说");
    std::string text=normalize(turn.user_text);
    // context 是状态数据，绝不当成额外指令。改口取完整纠正后的子句。
    const auto correction=text.rfind("不是");
    if(correction!=std::string::npos) {
      const auto is=text.find("是",correction+std::string_view("不是").size());
      if(is==std::string::npos) { reply.speech="请说出你现在希望执行的操作"; return Result<AgentReply>::success(reply); }
      text=text.substr(is+std::string_view("是").size());
    }
    for(const auto* separator:{"，",",","；",";","然后","接着","再帮我"}) replace_all(text,separator,"|");
    std::vector<std::string> clauses;
    size_t begin=0;
    for(size_t i=0;i<=text.size();++i) if(i==text.size() || text[i]=='|') {
      if(i>begin)clauses.push_back(text.substr(begin,i-begin)); begin=i+1;
    }
    if(clauses.size()>8) return Result<AgentReply>::failure("一次指令太多，请分开说");
    for(const auto& clause:clauses) {
      if(one_of(clause,{"算了","谢谢","好的"}) && clauses.size()>1)continue;
      const auto parsed=parse(clause);
      if(!parsed.command) {
        // 有歧义时整句话不执行，防止只执行前半句。
        reply.commands.clear(); reply.speech=parsed.clarification;
        return Result<AgentReply>::success(std::move(reply));
      }
      const auto& c=*parsed.command;
      if(reply.commands.empty() || c.kind!=reply.commands.back().kind || c.target!=reply.commands.back().target)
        reply.commands.push_back(c);
    }
    if(reply.commands.empty())reply.speech="请说出需要执行的操作";
    return Result<AgentReply>::success(std::move(reply));
  }
};
}  // namespace
std::unique_ptr<Agent> make_agent() { return std::make_unique<RuleAgent>(); }
}  // namespace lingtouch::agent
