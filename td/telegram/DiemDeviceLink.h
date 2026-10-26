#pragma once

#include "td/telegram/DiemRawQuery.h"
#include "td/utils/base64.h"
#include "td/utils/misc.h"
#include "td/utils/Status.h"
#include "td/utils/tl_parsers.h"

namespace td {

struct DiemDeviceLink {
  string token;
  string parameter;
};

inline bool is_diem_link_parameter(Slice parameter) {
  if (parameter.empty() || parameter.size() > 4096) {
    return false;
  }
  for (auto c : parameter) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
      return false;
    }
  }
  return base64url_decode(parameter).is_ok();
}

inline Result<DiemDeviceLink> parse_diem_device_link(Slice link, bool require_parameter) {
  Slice prefix("tg://login?");
  if (!begins_with(to_lower(link), prefix)) {
    return Status::Error(400, "AUTH_TOKEN_INVALID");
  }
  auto query = split(link.substr(prefix.size()), '#').first;
  DiemDeviceLink result;
  bool has_token = false;
  bool has_parameter = false;
  for (auto part : full_split(query, '&')) {
    auto field = split(part, '=');
    auto name = to_lower(field.first);
    if (name == "token") {
      if (has_token) {
        return Status::Error(400, "AUTH_TOKEN_INVALID");
      }
      has_token = true;
      auto token = base64url_decode(field.second);
      if (token.is_error() || token.ok().empty()) {
        return Status::Error(400, "AUTH_TOKEN_INVALID");
      }
      result.token = token.move_as_ok();
    } else if (require_parameter && name == "blah") {
      if (has_parameter || !is_diem_link_parameter(field.second)) {
        return Status::Error(400, "DEVICE_LINK_INVALID");
      }
      has_parameter = true;
      result.parameter = field.second.str();
    }
  }
  if (!has_token) {
    return Status::Error(400, "AUTH_TOKEN_INVALID");
  }
  if (require_parameter && !has_parameter) {
    return Status::Error(400, "DEVICE_LINK_REQUIRED");
  }
  return result;
}

inline string get_diem_device_link(Slice token, Slice parameter) {
  auto link = "tg://login?token=" + base64url_encode(token);
  if (!parameter.empty()) {
    link += "&blah=" + parameter.str();
  }
  return link;
}

inline bool is_diem_device_link_confirmation(Slice query) {
  if (query.size() > 131072) {
    return false;
  }
  TlParser parser(query);
  auto wrapper = parser.fetch_int();
  auto response = parser.fetch_string<Slice>();
  auto method = parser.fetch_int();
  auto token = parser.fetch_string<Slice>();
  parser.fetch_end();
  return parser.get_error() == nullptr && wrapper == DiemRawQuery::INVOKE_WITH_DEVICE_LINK &&
         method == telegram_api::auth_acceptLoginToken::ID && !response.empty() && response.size() <= 65536 &&
         !token.empty();
}

}  // namespace td
