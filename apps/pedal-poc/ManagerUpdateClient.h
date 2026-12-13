#pragma once

#if defined(ARDOR_HAS_UI)
#include "ui/UiModel.h"

#include <string>

namespace ardor {

bool managerUpdateRequest(const std::string& method, const std::string& path,
                          const std::string& body, DeviceUpdateStatus& result,
                          std::string& error);

} // namespace ardor
#endif
