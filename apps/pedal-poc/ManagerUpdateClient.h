#pragma once

#if defined(ARDOR_HAS_UI)
#include "ui/LvglUi.h"

#include <string>
#include <vector>

namespace ardor {

bool managerUpdateRequest(const std::string& method, const std::string& path,
                          const std::string& body, DeviceUpdateStatus& result,
                          std::string& error);
bool managerWifiStatusRequest(const std::string& method, const std::string& path,
                              const std::string& body, DeviceWifiStatus& result,
                              std::string& error);
bool managerWifiScanRequest(std::vector<WifiScannedNetwork>& networks,
                            std::string& error);

} // namespace ardor
#endif
