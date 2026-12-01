#include "lingtouch/agent/wake.h"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <string_view>

namespace lingtouch::agent {
std::optional<std::string> wake_command(const std::string& transcript) {
  std::string text=transcript;
  text.erase(std::remove_if(text.begin(),text.end(),[](unsigned char c){return c<=32;}),text.end());
  // ASR may spell the same spoken name with homophones. Tolerate only the full
  // wake prefix, never rewrite command targets or match a mention mid-sentence.
  const std::array<std::initializer_list<std::string_view>,4> syllables{{
    {"灵","零","铃","玲","凌","领","令","龄","岭","陵","聆"},
    {"触","处","出","初","楚"}, {"随","隋","遂"}, {"行","形","型","兴","星"}
  }};
  size_t prefix=0;
  for(const auto& syllable:syllables) {
    size_t length=0;
    for(const auto character:syllable)if(text.compare(prefix,character.size(),character)==0){length=character.size();break;}
    if(!length)return std::nullopt;
    prefix+=length;
  }
  text.erase(0,prefix);
  while(!text.empty()) {
    bool removed=false;
    for(const auto* mark:{"，","。","！","？",",",".","!","?","：",":"}) {
      const std::string word=mark;
      if(text.compare(0,word.size(),word)==0){text.erase(0,word.size());removed=true;break;}
    }
    if(!removed)break;
  }
  return text;
}
}
