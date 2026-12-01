#pragma once
#include <string>
#include <stdexcept>

namespace gbrowser {
inline std::string StagedProfileRelative(std::string path) {
  const auto need = [](bool value, const char* message) { if (!value) throw std::runtime_error(message); };
  need(!path.empty() && path.size() <= 200, "Invalid staged profile path length");
  for (auto& c : path) {
    need((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '/',
        "Unsupported staged profile path character");
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  size_t begin = 0;
  unsigned depth = 0;
  do {
    const auto end = path.find('/', begin);
    const auto part = path.substr(begin, end == std::string::npos ? end : end - begin);
    need(!part.empty() && part.size() <= 64 && part != "." && part != ".." &&
        part.back() != '.' && ++depth <= 8, "Invalid staged profile path component");
    const auto stem = part.substr(0, part.find('.'));
    const bool device = stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
        (stem.size() == 4 && (stem.substr(0, 3) == "com" || stem.substr(0, 3) == "lpt") &&
         stem[3] >= '1' && stem[3] <= '9');
    need(!device, "Staged profile device path rejected");
    if (end == std::string::npos) break;
    begin = end + 1;
  } while (true);
  need(path != "name.txt" && path.rfind("name.txt/", 0) != 0,
          "Staged profile metadata is reserved");
  return path;
}
}
