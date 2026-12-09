# Stadia Bluetooth pairing and HID startup on Windows

The Stadia Controller must be running Google's Bluetooth-mode firmware.
Windows discovers the controller, pairs it and manages the BLE bond. The
standalone UMDF driver enters the path when Plug and Play starts the
controller's HID-over-GATT (HOGP) service node. Its role is to turn that
paired Bluetooth service into a working native HID gamepad with input and
rumble. [Windows Bluetooth stack](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/bluetooth-driver-stack) · [HID over GATT Profile](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/HOGP_v1.0/out/en/index-en.html)

```mermaid
sequenceDiagram
    participant C as Stadia Controller
    participant B as Windows Bluetooth stack
    participant P as Windows Plug and Play
    participant D as StadiaHogpUmdf.dll
    participant H as Windows HIDClass

    C-->>B: Advertise in Bluetooth pairing mode
    B->>C: Establish the LE connection and pair
    B->>P: Enumerate the paired device and HID service 0x1812
    P->>D: Select the Stadia INF and start the UMDF transport
    D->>B: Open HID service and set active connection mode
    D->>B: Read Report Map and configure input notifications
    H->>D: Request HID attributes and descriptors
    D-->>H: Return Stadia identity and controller Report Map
    C-->>B: Notify an input report
    B-->>D: Deliver the characteristic value
    D-->>H: Complete a queued HID read
    H->>D: Send HID output report 0x05
    D->>B: Write four motor bytes with response
    B->>C: Send the GATT write
    C-->>B: Acknowledge the write
    B-->>D: Return communication status
    D-->>H: Complete the output request
```

## From the Bluetooth bond to the driver

1. **Discovery and bonding.** When the controller advertises in pairing
   mode, Windows can discover it in **Settings → Bluetooth & devices**.
   Windows establishes the LE connection and stores the bond used for future
   connections. Service discovery and device enumeration provide the HID
   service and identity that Plug and Play uses. These stages run in the
   Windows Bluetooth stack. The driver trace begins at the service node.
   [HOGP connection establishment, section 5](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/HOGP_v1.0/out/en/index-en.html) · [Using the Windows Bluetooth stack](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/using-the-bluetooth-driver-stack)
2. **Service enumeration.** The tested controller appeared under a `BTHLE`
   parent with a `BTHLEDEVICE` child for service UUID `0x1812`. The child exposes
   the Bluetooth address, HID service attribute handle, vendor, product and
   revision as device properties. The package declares the following hardware ID.

   ```text
   BTHLEDevice\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&0218d1_PID&9400
   ```

3. **Binding.** When the standalone INF is selected, Windows configures the
   inbox `mshidumdf` and `WUDFRd` services and loads `StadiaHogpUmdf.dll` as the
   sole UMDF transport on that node. The controller pairing can be reused
   when switching packages. Driver choice is a separate Plug and Play step.
   When both packages were staged on the test machine, removing the bond and
   pairing again selected the older patched clone. That package was later
   removed from the Driver Store. [Package INF](../drivers/StadiaHogpUmdf/StadiaHogpUmdf.inf) · [Windows driver selection](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/how-windows-selects-a-driver-for-a-device)

## How the driver makes the paired controller usable

1. **Start the HID transport.** `EnterD0` reads the device properties and
   starts `RunTransport`. The worker initializes WinRT, creates a GATT client
   for the known address, discovers `0x1812` and opens the matching service
   instance. It sets the inbox driver's active connection mode `2` on both
   GATT objects. An early build opened the service successfully and lost the
   link seconds later. With the active mode set, input and output continued
   working after discovery. [Driver startup](../drivers/StadiaHogpUmdf/Driver.cpp) · [GATT ABI and trace anchors](stadia-hogp-private-gatt-abi.md)
2. **Provide the native descriptors.** The worker reads HID Information
   (`0x2A4A`) and the Report Map (`0x2A4B`). It parses the numbered report
   sizes and matches each Report characteristic (`0x2A4D`) to its two-byte
   Report Reference (`0x2908`). Once setup completes, HIDClass can retrieve
   the raw Report Map and a HID descriptor built from HID Information and the
   map size. The tested controller exposed VID `18D1`, PID `9400`, revision
   `0100`, an 11-byte input report, a 5-byte output report and no feature
   report. [Transport code](../drivers/StadiaHogpUmdf/PrivateGatt.cpp) · [HOGP Report Map and Report characteristics](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/HOGP_v1.0/out/en/index-en.html)
3. **Receive input.** The worker registers a value-changed handler on the
   input characteristic and writes `01 00` to its CCCD (`0x2902`) to enable
   notifications. A notification contains the report payload. The callback
   checks the payload length and prepends the ID from the Report Reference
   before the worker completes a queued `IOCTL_HID_READ_REPORT`. A physical
   button press produced a ten-byte payload delivered to HIDClass as an
   11-byte report with ID `0x03`. [Input routing](../drivers/StadiaHogpUmdf/Driver.cpp) · [Live verification](../drivers/StadiaHogpUmdf/README.md#verification-record)
4. **Send rumble.** The stock validator expects `Read`, `Write` and
   `Write Without Response` on an output characteristic. The Stadia exposes
   `Read` and `Write` for report `0x05`. The standalone transport accepts the
   `Write` property for that report. `HidD_SetOutputReport` becomes
   `IOCTL_UMDF_HID_SET_OUTPUT_REPORT`. The worker validates the five-byte
   report and sends its four motor bytes with response. `IOCTL_HID_WRITE_REPORT`
   uses the same acknowledged write. A successful GATT result completes the
   request with the HID report length. [Inbox validator](HidOverGatt-2026-12-08-analysis.md) · [UMDF set-output-report IOCTL](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/hidport/ni-hidport-ioctl_umdf_hid_set_output_report)

## Disconnect and reconnect

When the service goes out of D0, the worker cancels pending GATT waits,
detaches and removes event handlers, and releases the session. WDF purges
pending HID requests. On the next D0 entry, the driver discovers the service
and characteristics again and re-enables notifications. If the service
stays present and its connection status changes, the status callback wakes
the worker to clear buffered input on disconnect or re-enable notifications
when the service reports connected again.

The live reconnect test kept the Bluetooth pairing. Windows selected the
same standalone INF after the controller disappeared and returned. The
trace showed handler removal followed by a new service open, another
182-byte Report Map read and a successful notification configuration. A new
button report reached HIDClass, and the pulse and stop output writes again
returned GATT communication status `0`. [Live verification](../drivers/StadiaHogpUmdf/README.md#verification-record)
