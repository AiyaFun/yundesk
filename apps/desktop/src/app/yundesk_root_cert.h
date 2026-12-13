#ifndef YUNDESK_ROOT_CERT_H_
#define YUNDESK_ROOT_CERT_H_

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace crossdesk {

inline constexpr const char* kYunDeskRootCertPem = R"YUNDESK_PEM(-----BEGIN CERTIFICATE-----
MIIF6TCCA9GgAwIBAgIUVIQH5SGO9DL8yNy4zQ3oifq4KkswDQYJKoZIhvcNAQEL
BQAwfDELMAkGA1UEBhMCQ04xETAPBgNVBAgMCFpoZWppYW5nMREwDwYDVQQHDAhI
YW5nemhvdTESMBAGA1UECgwJQ3Jvc3NEZXNrMRIwEAYDVQQLDAlDcm9zc0Rlc2sx
HzAdBgNVBAMMFjQzLjE0My4xMDEuMTQ1IFJvb3QgQ0EwHhcNMjYxMjA3MDU0NDI1
WhcNMzYxMjA0MDU0NDI1WjB8MQswCQYDVQQGEwJDTjERMA8GA1UECAwIWmhlamlh
bmcxETAPBgNVBAcMCEhhbmd6aG91MRIwEAYDVQQKDAlDcm9zc0Rlc2sxEjAQBgNV
BAsMCUNyb3NzRGVzazEfMB0GA1UEAwwWNDMuMTQzLjEwMS4xNDUgUm9vdCBDQTCC
AiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBALji4lXa2V2fjffOne0Dn0m2
5Ha6SsIvX42R4q/cELgqgosTb9NyyFJ62YPbu7hJBdF3ZDGd3o5K2eMOJ7shIS86
X0+6rkiOA4SyDS5Y0vjlCb6Ekd+D59CVksl3zafYBcChbqEPAdmhwEj7qwYkRwzG
NpzFZKgj5jhgrLk/xY6ybtkm3Hej2lVTMIw4eQ6Lwq2CTjFnTejGjXHJUSmK8wgz
LEwwhK/n4Hb1yKQGS62CQrW7sPCzOS9lvxU+CJAM3y2WL2F92CdxdpD1bnfBQKTq
s7gDTCIWalwLAu8SzQiEynGFw0hUAA63vx/JkFbJ1Db8WcVo7Y7TEhCS6kbiR+xs
QRbjVxkiEEBu5xjxBioyIsm68JMyzG43mm2e00mmZsN0ym6pu4+8KWLdvDlcDjmM
iMF6N2ALT/lZSaWNJmwnU5EZu/J4BPV5Kntzi1kP8v0m9XzzSRU++/GwktizozRq
E3XM2Hvf+kpgI8CsNxfJS16YeKHY/a2TXg7FueGHoO+Sn9Ke15RCfYGHoTLclTcs
0TYxsgFpYv12HWdEPycdnh2Eefc7lBeSHEqSnOOIGAlzWk5G0rSS7FZcNhasvGNS
PWAQqMMHzeoprcWWL3taEbR9GnB1xZDRMvXQfwAzenckyqHdcEOnFuRThRYmCDzU
44JjXLgvyBxpDLvsQFVFAgMBAAGjYzBhMB8GA1UdIwQYMBaAFIjcromCkz4ulKCg
BEsCYl/oWanRMA8GA1UdEwEB/wQFMAMBAf8wDgYDVR0PAQH/BAQDAgEGMB0GA1Ud
DgQWBBSI3K6JgpM+LpSgoARLAmJf6Fmp0TANBgkqhkiG9w0BAQsFAAOCAgEALsBf
8EjtRns4UWp5mInWqzad1FGlnY8gFy9lKRx3ZSbrgdBvIKnlS0TKTMzFZjhbK/HX
KsyDKtPIK/M7pO4oMtMnJsYfFpMiARLjo/+pB+TjEtQN10zvKVtyHj8DeCv188IB
WgkB55532Yna7Dm4FXFcsFeUz7DBKdrSwBhkf2NdFGIAa1FgELKB8WEZOYsYFy+E
8grbCjIhYDCPFtrD1Ehb2xJbs8FAdGuW+BcYHZG8zv+Opr8nAzInyBWw+6dN4gGk
CayOTmrSyoJ4ZjSW+rm1300SyjtAT2qG/ZKIddRadGd23km5mWRHSbQrvxdd4hgw
iHLWHZjYbkKD+1nKibAsntSQoZlUFzwmsMKzpRPMeFL4w7Hf5fn0/10Y3syFHDA+
HXjmjYJUCRMKxfOCK+EvndXHLxlqDEFplBdryMjFNTJB0mTQJKmZCs9u6t10WCgK
gX/8LFvzIGg8dDSNzP8fhFSjX7RZphP0ZY04fU6q9ThHwyjWGSFQof1zojkVhYbv
T9kOd9oAFNMoFV0kjOs7gD92i8ca5iglTYKKjlckwu4gdMWO53CLKv/o3Gk9J7PP
Hx8KxjYLmrDcupZI5RfJ87pARl1GwRto9RK8tHLCllHjWvfr4X/jiJsggtKNB1VX
LuHOp3+gMq/MiEiDLj9NjYn2sTL+H9FMfzCn2Kc=
-----END CERTIFICATE-----
)YUNDESK_PEM";

inline void InstallYunDeskRootCertEnv() {
  const char* existing = std::getenv("SSL_CERT_FILE");
  if (existing && *existing) return;
  std::error_code ec;
  const auto cert_path = std::filesystem::temp_directory_path(ec) / "yundesk_root.crt";
  if (ec) return;
  std::ofstream out(cert_path, std::ios::binary | std::ios::trunc);
  if (!out) return;
  out << kYunDeskRootCertPem;
  out.close();
  const std::string path_str = cert_path.string();
#ifdef _WIN32
  _putenv_s("SSL_CERT_FILE", path_str.c_str());
#else
  setenv("SSL_CERT_FILE", path_str.c_str(), 0);
#endif
}

}  // namespace crossdesk

#endif
