#pragma once
#include "harmony_usb_transport.h"

namespace lingtouch {
// The Worker owns the system pipe. Native duplicates its borrowed fd and owns
// only that duplicate. The shared capture session supplies protocol/calibration.
class HarmonyFdUsbTransport final : public CameraUsbTransport {
 public:
  explicit HarmonyFdUsbTransport(std::shared_ptr<HarmonyUsbBridge>);
  ~HarmonyFdUsbTransport() override;
  CameraStatus enumerate(std::vector<CameraUsbDevice>&) override;
  CameraStatus open(const std::string&) override;
  CameraStatus claim(int) override;
  CameraStatus set_alt(int,int) override;
  CameraStatus control(const CameraUsbControl&,std::vector<uint8_t>&) override;
  CameraStatus start_iso(const CameraIsoConfig&,PacketSink,EventSink) override;
  CameraStatus stop_iso() override;
  CameraStatus close() override;
 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};
} // namespace lingtouch
