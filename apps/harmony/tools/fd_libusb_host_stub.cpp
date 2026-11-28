// Host Node-API lifecycle/authorization tests only. Never linked into the app.
// Native USB behavior is exercised by test_harmony_fd_usb_transport instead.
// This boundary deliberately refuses initialization; it cannot fake capture.
#include <libusb.h>
#include <cstdlib>

extern "C" {
int LIBUSB_CALL libusb_init_context(libusb_context**,const libusb_init_option[],int) {
  return std::getenv("LINGTOUCH_FD_HOST_NO_DEVICE")?LIBUSB_ERROR_NO_DEVICE:LIBUSB_ERROR_NOT_SUPPORTED;
}
void LIBUSB_CALL libusb_exit(libusb_context*) {}
const char* LIBUSB_CALL libusb_error_name(int code) {
  return code==LIBUSB_ERROR_NO_DEVICE?"LIBUSB_ERROR_NO_DEVICE":"LIBUSB_ERROR_NOT_SUPPORTED";
}
int LIBUSB_CALL libusb_wrap_sys_device(libusb_context*,intptr_t,libusb_device_handle**) { return LIBUSB_ERROR_NOT_SUPPORTED; }
void LIBUSB_CALL libusb_close(libusb_device_handle*) {}
libusb_device* LIBUSB_CALL libusb_get_device(libusb_device_handle*) { return nullptr; }
int LIBUSB_CALL libusb_get_device_descriptor(libusb_device*,libusb_device_descriptor*) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_get_device_speed(libusb_device*) { return LIBUSB_SPEED_UNKNOWN; }
int LIBUSB_CALL libusb_get_max_iso_packet_size(libusb_device*,unsigned char) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_claim_interface(libusb_device_handle*,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_release_interface(libusb_device_handle*,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_set_interface_alt_setting(libusb_device_handle*,int,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_kernel_driver_active(libusb_device_handle*,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_detach_kernel_driver(libusb_device_handle*,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_attach_kernel_driver(libusb_device_handle*,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_set_auto_detach_kernel_driver(libusb_device_handle*,int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_control_transfer(libusb_device_handle*,uint8_t,uint8_t,uint16_t,uint16_t,unsigned char*,uint16_t,unsigned int) { return LIBUSB_ERROR_NOT_SUPPORTED; }
libusb_transfer* LIBUSB_CALL libusb_alloc_transfer(int) { return nullptr; }
void LIBUSB_CALL libusb_free_transfer(libusb_transfer*) {}
int LIBUSB_CALL libusb_submit_transfer(libusb_transfer*) { return LIBUSB_ERROR_NOT_SUPPORTED; }
int LIBUSB_CALL libusb_cancel_transfer(libusb_transfer*) { return LIBUSB_ERROR_NOT_SUPPORTED; }
void LIBUSB_CALL libusb_interrupt_event_handler(libusb_context*) {}
int LIBUSB_CALL libusb_handle_events_timeout_completed(libusb_context*,timeval*,int*) { return LIBUSB_ERROR_NOT_SUPPORTED; }
}
