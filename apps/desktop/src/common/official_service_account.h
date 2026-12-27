#ifndef _OFFICIAL_SERVICE_ACCOUNT_H_
#define _OFFICIAL_SERVICE_ACCOUNT_H_

#include <string>
#include <string_view>

#include "clipsync/clip_crypto.h"

namespace crossdesk {

// The official relay must not carry clipboards, or it would break down under
// them. Its operator has allowed that for an account of their own. This file is
// public, so it holds the SHA-256 of the address in lower case. Both ends of a
// connection have to be signed in to that account.
inline constexpr std::string_view kOfficialRelayAccount =
    "2e1cffcaea3deac63133f056f8f89c940dcbffdb68514b5cb86e6be62a95d3d9";
// Server-issued account UID (SHA-256, lower case) for the same single operator
// account, used when /v1/me masks the email display string.
inline constexpr std::string_view kOfficialRelayAccountUid =
    "9abcba77dc95188c23c4b317f33bb7186f68378f74c3fcc2f49ad46952965778";

// `account` must be an address or server-issued UID that the account service
// has checked. Nicknames can be anything. `allowed` is for tests.
inline bool MayUseOfficialRelay(std::string_view account,
                                std::string_view allowed = kOfficialRelayAccount) {
  constexpr std::string_view kSpace = " \t\r\n";
  const auto first = account.find_first_not_of(kSpace);
  if (first == std::string_view::npos) return false;
  std::string name(account.substr(first, account.find_last_not_of(kSpace) - first + 1));
  for (auto& c : name)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  const std::string digest = clipsync::Sha256Hex(name);
  return digest == allowed ||
         (allowed == kOfficialRelayAccount && digest == kOfficialRelayAccountUid);
}

}  // namespace crossdesk

#endif
