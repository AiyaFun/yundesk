/*
 * @Author: DI JUNKUN
 * @Date: 2026-10-02
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CONTROLLER_PROTOCOL_H_
#define _CONTROLLER_PROTOCOL_H_

#include "../../../libs/controller/include/mobile_controller_protocol.h"
namespace crossdesk::android_controller {
// 手机屏的消息，见 docs/phone-screen.md。
constexpr size_t kMaxPhoneMessageBytes = 48 * 1024;
inline bool IsPhoneReply(const nlohmann::json& message) {
  if (!message.is_object()) return false;
  const auto type = message.find("type");
  return type != message.end() &&
         (*type == "yundesk_phone_screen_status" || *type == "yundesk_apps_status");
}
inline bool IsPhoneRequest(std::string_view data) {
  const auto message = nlohmann::json::parse(data.begin(), data.end(), nullptr, false);
  if (!message.is_object()) return false;
  const auto type = message.find("type");
  return type != message.end() && (*type == "yundesk_phone_screen" || *type == "yundesk_apps");
}
// RemoteAction 不认识这个字段，转成它再转回来就丢了，所以从原消息补到要转发的那份里。
// 返回 false 表示字段不合法，整条消息都不能用。
inline bool CopyPhoneScreenVersion(const nlohmann::json& source, std::string& forwarded) {
  if (!source.is_object()) return true;
  const auto info = source.find("host_info");
  if (info == source.end() || !info->is_object()) return true;
  const auto version = info->find("phone_screen_version");
  if (version == info->end()) return true;
  if (!version->is_number_unsigned() || version->get<uint64_t>() > UINT32_MAX) return false;
  auto message = nlohmann::json::parse(forwarded, nullptr, false);
  if (!message.is_object() || !message["host_info"].is_object()) return true;
  message["host_info"]["phone_screen_version"] = *version;
  forwarded = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  return true;
}
using mobile_controller::SecureAttentionMessage;
using mobile_controller::PrivacyMessage;
using mobile_controller::VideoSettingsMessage;
using mobile_controller::NetworkReport;
using mobile_controller::RelativeMouseMessage;
}

#endif
