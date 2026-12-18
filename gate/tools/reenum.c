// gate tools/reenum.c: re-enumerate the USB device at one locationID (host side only; macOS IOKit, public API).
// Used by lib/usb.sh when a phone's console has been silent too long (console stall, 17 Dec): the phone side's
// USB console can wedge with the kernel alive; a re-enumeration from the host brings it back. Never touches the phone.
//   reenum 0xLOCATION   -> prints "open 0x0" "reenumerate 0x0", or "no device at 0x..."; exit 0 done, 1 error, 3 no device
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <IOKit/IOCFPlugIn.h>
int main(int c, char **v) {
  if (c < 2) { fprintf(stderr, "usage: reenum 0xLOCATION\n"); return 2; }
  UInt32 want = (UInt32)strtoul(v[1], 0, 0);
  io_iterator_t it; io_service_t s; int done = 0, rc = 0;
  if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(kIOUSBDeviceClassName), &it) != KERN_SUCCESS) return 1;
  while ((s = IOIteratorNext(it))) {
    CFNumberRef n = (CFNumberRef)IORegistryEntryCreateCFProperty(s, CFSTR("locationID"), 0, 0); UInt32 loc = 0;
    if (n) { CFNumberGetValue(n, kCFNumberSInt32Type, &loc); CFRelease(n); }
    if (loc == want && !done) {
      IOCFPlugInInterface **pi; SInt32 sc; IOUSBDeviceInterface **d = NULL;
      kern_return_t k = IOCreatePlugInInterfaceForService(s, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID, &pi, &sc);
      if (k) { printf("plugin 0x%x\n", k); IOObjectRelease(s); return 1; }
      (*pi)->QueryInterface(pi, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID), (LPVOID *)&d);
      IODestroyPlugInInterface(pi);
      if (!d) { printf("no device interface\n"); IOObjectRelease(s); return 1; }
      IOReturn o = (*d)->USBDeviceOpen(d); printf("open 0x%x\n", o);
      IOReturn r = (*d)->USBDeviceReEnumerate(d, 0); printf("reenumerate 0x%x\n", r);
      if (!o) (*d)->USBDeviceClose(d);
      (*d)->Release(d);
      done = 1; rc = r ? 1 : 0;
    }
    IOObjectRelease(s);
  }
  IOObjectRelease(it);
  if (!done) { printf("no device at 0x%x\n", want); return 3; }
  return rc;
}
