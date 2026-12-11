#pragma once

#include <windows.h>
#include <objbase.h>

#include "iasiodrv.h"

namespace soundfork {

enum class PlaybackMode { vendor_asio, windows_shared, windows_exclusive };

constexpr bool needs_application_relay(PlaybackMode mode) noexcept {
  return mode != PlaybackMode::windows_shared;
}

class IBackendFactory {
 public:
  virtual ~IBackendFactory() = default;
  virtual HRESULT create(IASIO** driver) noexcept = 0;
  virtual HRESULT create_with_mode(IASIO** driver, PlaybackMode* mode) noexcept {
    if (!mode) return E_POINTER;
    *mode = PlaybackMode::vendor_asio;
    return create(driver);
  }
};

class RegistryBackendFactory final : public IBackendFactory {
 public:
  HRESULT create(IASIO** driver) noexcept override;
  HRESULT create_with_mode(IASIO** driver, PlaybackMode* mode) noexcept override;
};

class ClsidBackendFactory final : public IBackendFactory {
 public:
  explicit ClsidBackendFactory(CLSID backend_clsid) noexcept;
  HRESULT create(IASIO** driver) noexcept override;

 private:
  CLSID backend_clsid_{};
};

}  // namespace soundfork
