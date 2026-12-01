#pragma once
#include <string>
#include <string_view>
// Internal helpers shared by the pure URL policy and the context adapter.
namespace gbrowser::policy_detail {
std::string_view HttpsHost(const std::string& url);
std::string_view UrlPath(const std::string& url);
bool Game(std::string_view host);
bool TarouCloudApi(const std::string& url, const std::string& method);
bool TarouIconData(const std::string& url, const std::string& method);
}
