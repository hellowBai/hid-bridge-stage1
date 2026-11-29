#include <NimBLEDevice.h>
#include <NimBLEUtils.h>
#include <NimBLEServer.h>

#include "NimBLEHIDDevice.h"
#include "HIDTypes.h"
#include "HIDKeyboardTypes.h"
#include "sdkconfig.h"
#include "BleCompositeHID.h"
#include "BleConnectionStatus.h"
#include "ArduinoDefines.h"

// XORed into the BLE address before the random-static bits are forced on.
// 0 keeps the plain efuse-derived address. Defined weak so the application can
// override it (a strong definition in the sketch wins); keeping a default here
// also means the library still links in builds that do not care about it.
__attribute__((weak)) uint8_t hidBridgeAddrSalt = 0;

#include <sstream>
#include <iostream>
#include <iomanip>
#include "esp_mac.h"


#if defined(CONFIG_ARDUHAL_ESP_LOG)
#include "esp32-hal-log.h"
#define LOG_TAG "BLECompositeHID"
#else
#include "esp_log.h"
static const char *LOG_TAG = "BLECompositeHID";
#endif

#define SERVICE_UUID_DEVICE_INFORMATION        "180A"      // Service - Device information

#define CHARACTERISTIC_UUID_SYSTEM_ID          "2A23"      // Characteristic - System ID 0x2A23
#define CHARACTERISTIC_UUID_MODEL_NUMBER       "2A24"      // Characteristic - Model Number String - 0x2A24
#define CHARACTERISTIC_UUID_SOFTWARE_REVISION  "2A28"      // Characteristic - Software Revision String - 0x2A28
#define CHARACTERISTIC_UUID_SERIAL_NUMBER      "2A25"      // Characteristic - Serial Number String - 0x2A25
#define CHARACTERISTIC_UUID_FIRMWARE_REVISION  "2A26"      // Characteristic - Firmware Revision String - 0x2A26
#define CHARACTERISTIC_UUID_HARDWARE_REVISION  "2A27"      // Characteristic - Hardware Revision String - 0x2A27

uint16_t vidSource;
uint16_t vid;
uint16_t pid;
uint16_t guidVersion;
uint16_t hidType;
std::string modelNumber;
std::string softwareRevision;
std::string serialNumber;
std::string firmwareRevision;
std::string hardwareRevision;
std::string systemID;

std::string uint8_to_hex_string(const uint8_t *v, const size_t s) {
  std::stringstream ss;

  ss << std::hex << std::setfill('0');

  for (int i = 0; i < s; i++) {
    ss << std::hex << std::setw(2) << static_cast<int>(v[i]);
  }

  return ss.str();
}

BleCompositeHID::BleCompositeHID(std::string deviceName, std::string deviceManufacturer, uint8_t batteryLevel) : _hid(nullptr)
{
    this->deviceName = deviceName.substr(0, CONFIG_BT_NIMBLE_GAP_DEVICE_NAME_MAX_LEN - 1);
    this->deviceManufacturer = deviceManufacturer;
    this->batteryLevel = batteryLevel;
    this->_connectionStatus = new BleConnectionStatus();   
}

BleCompositeHID::~BleCompositeHID()
{
    delete this->_connectionStatus;
}

void BleCompositeHID::begin()
{
    this->begin(BLEHostConfiguration());
}

void BleCompositeHID::begin(const BLEHostConfiguration& config)
{
    _configuration = config; // we make a copy, so the user can't change actual values midway through operation, without calling the begin function again

    modelNumber = _configuration.getModelNumber();
    softwareRevision = _configuration.getSoftwareRevision();
    serialNumber = _configuration.getSerialNumber();
    firmwareRevision = _configuration.getFirmwareRevision();
    hardwareRevision = _configuration.getHardwareRevision();
    systemID = _configuration.getSystemID();

    vidSource = _configuration.getVidSource();
	vid = _configuration.getVid();
	pid = _configuration.getPid();
	guidVersion = _configuration.getGuidVersion();
    hidType = _configuration.getHidType();

#ifndef PNPVersionField
    // Legacy behaviour for versions of Nimble <= 1.4.1
	uint8_t high = highByte(vid);
	uint8_t low = lowByte(vid);

	vid = low << 8 | high;

	high = highByte(pid);
	low = lowByte(pid);

	pid = low << 8 | high;
	
	high = highByte(guidVersion);
	low = lowByte(guidVersion);
	guidVersion = low << 8 | high;
#endif
    
    // Start BLE server
    xTaskCreate(this->taskServer, "server", 20000, (void *)this, 5, NULL);
}

void BleCompositeHID::end(void)
{
    vTaskDelete(this->_autoSendTaskHandle);
}

void BleCompositeHID::timedSendDeferredReports(void *pvParameter)
{
    BleCompositeHID *BleCompositeHIDInstance = (BleCompositeHID *)pvParameter;

    if (BleCompositeHIDInstance->_hid)
    {
        std::function<void()> reportFunc;
        while(BleCompositeHIDInstance->_deferredReports.ConsumeSync(reportFunc)){
            reportFunc();
            if(BleCompositeHIDInstance->_configuration.getQueueSendRate() > 0)
                vTaskDelay((1000 / BleCompositeHIDInstance->_configuration.getQueueSendRate()) / portTICK_PERIOD_MS);
        }
    }
}

void BleCompositeHID::addDevice(BaseCompositeDevice *device)
{
    device->_parent = this;
    _devices.push_back(device);
}

bool BleCompositeHID::isConnected()
{
    return this->_connectionStatus->isConnected();
}

void BleCompositeHID::setBatteryLevel(uint8_t level)
{
    this->batteryLevel = level;
    if (this->_hid)
    {
        this->_hid->setBatteryLevel(this->batteryLevel,this->isConnected()?true:false);
		
        // if (this->_configuration.getAutoReport())
        // {
        //     // TODO: Send report?
        // }
    }
}

void BleCompositeHID::queueDeviceDeferredReport(std::function<void()> && reportFunc)
{
    this->_deferredReports.Produce(std::forward<std::function<void()>>(reportFunc));
}

void BleCompositeHID::sendDeferredReports()
{
    if (this->_hid)
    {
        std::function<void()> reportFunc;
        while(this->_deferredReports.Consume(reportFunc)){
            reportFunc();
        }
    }
}

void BleCompositeHID::taskServer(void *pvParameter)
{
    BleCompositeHID *BleCompositeHIDInstance = (BleCompositeHID *)pvParameter; // static_cast<BleCompositeHID *>(pvParameter);

    // Use the procedure below to set a custom Bluetooth MAC address
    // Compiler adds 0x02 to the last value of board's base MAC address to get the BT MAC address, so take 0x02 away from the value you actually want when setting
    //uint8_t newMACAddress[] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF - 0x02};
    //esp_base_mac_addr_set(&newMACAddress[0]); // Set new MAC address 
    NimBLEDevice::init(BleCompositeHIDInstance->deviceName);

    // [HID-Bridge patch] Ask for a large ATT MTU up front.
    //
    // NimBLE leaves the preferred MTU at the 23-byte minimum unless told
    // otherwise. A 23-byte ATT MTU makes primary-service discovery need dozens
    // of round trips for a descriptor as large as the HID service (report map is
    // 134 bytes here), and hosts can give up or time out mid-discovery - which
    // looks exactly like "the HID service does not exist". Every real BLE
    // keyboard requests 185+.
    NimBLEDevice::setMTU(517);

    // [HID-Bridge patch] Pin a stable random-static BLE address.
    //
    // Why this matters: the ESP32 has no public BLE address, so NimBLE generates
    // a fresh random-static address on every boot. macOS keys paired devices by
    // address, so each power cycle looked like a brand-new peripheral - the
    // Bluetooth pane ended up with one dead "HID-Bridge-Test" row per reboot,
    // none of which could be connected.
    //
    // Two mistakes in the first version of this patch, both fixed here:
    //   1. setOwnAddr(const uint8_t*) passes the bytes straight through to
    //      ble_hs_id_set_rnd(), which validates the *last* byte (addr[5] & 0xC0)
    //      because it expects little-endian storage order. The address was given
    //      in display order, so the check failed with BLE_ERR_INV_HCI_CMD_PARMS
    //      and the call silently did nothing. The NimBLEAddress overload below
    //      lets the library reverse the bytes correctly.
    //   2. setOwnAddrType() ran first and returns an error while no random
    //      address exists yet, so m_ownAddrType was never updated either.
    //
    // The address is derived from the efuse MAC so it survives reboots and
    // reflashes; the top two bits of the MSB are forced to 11 as random-static
    // addresses require.
    {
        uint8_t mac[6] = {0};
        esp_read_mac(mac, ESP_MAC_BT);
        // Identity salt, supplied by the application. Hosts cache the GATT
        // database per device address, so a firmware fix that adds services is
        // invisible to a host that already cached the old (empty) table. Bumping
        // the salt gives the board a fresh identity without touching hardware.
        mac[0] ^= hidBridgeAddrSalt;
        mac[0] |= 0xC0;
        NimBLEDevice::setOwnAddr(NimBLEAddress(mac, BLE_ADDR_RANDOM));
        NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_RANDOM);  // must run AFTER setOwnAddr
    }
    //Set the 2M PHY as default for tx and rx. Should be safe to add since if there's no compatibility or unrealibility the bt adapter on the host will re-negotiate this.
    //NimBLE-Arduino 2.x only exposes setDefaultPhy() when extended advertising is
    //compiled in (CONFIG_BT_NIMBLE_EXT_ADV). The prebuilt NimBLE shipped with
    //Arduino core 2.0.17 leaves it off, so guard the call instead of failing to build.
#if CONFIG_BT_NIMBLE_EXT_ADV
    NimBLEDevice::setDefaultPhy(BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK);
#endif
    NimBLEServer *pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(BleCompositeHIDInstance->_connectionStatus);
    pServer->advertiseOnDisconnect(true);
    BleCompositeHIDInstance->_hid = new NimBLEHIDDevice(pServer);
    BleCompositeHIDInstance->_connectionStatus->setConfiguration(&BleCompositeHIDInstance->_configuration);
    
    // Setup the HID descriptor buffers
    size_t totalBufferSize = 2048;
    uint8_t tempHidReportDescriptor[totalBufferSize];
    int hidReportDescriptorSize = 0;
    ESP_LOGD(LOG_TAG, "About to init devices");
    
    // Setup child devices to build the HID report descriptor
    for(auto device : BleCompositeHIDInstance->_devices){
        ESP_LOGD(LOG_TAG, "Before device %s init", device->getDeviceConfig()->getDeviceName());
        device->init(BleCompositeHIDInstance->_hid);
        ESP_LOGD(LOG_TAG, "After device %s init", device->getDeviceConfig()->getDeviceName());
        
        auto config = device->getDeviceConfig();
        size_t reportSize = config->makeDeviceReport(tempHidReportDescriptor + hidReportDescriptorSize, totalBufferSize);
        
        if(reportSize >= BLE_ATT_ATTR_MAX_LEN){
            ESP_LOGE(LOG_TAG, "Device report size %d is larger than max buffer size %d", reportSize, BLE_ATT_ATTR_MAX_LEN);
            return;
        } else if(reportSize == 0){
            ESP_LOGE(LOG_TAG, "Device report size is 0");
            return;
        } else {
            ESP_LOGD(LOG_TAG, "Created device %s with report size %d", config->getDeviceName(), reportSize);
        }
        hidReportDescriptorSize += reportSize;
    }
    ESP_LOGD(LOG_TAG, "Final hidReportDescriptorSize: %d", hidReportDescriptorSize);

    // Set the report map
    uint8_t customHidReportDescriptor[hidReportDescriptorSize];
    memcpy(&customHidReportDescriptor, tempHidReportDescriptor, hidReportDescriptorSize);
    BleCompositeHIDInstance->_hid->setReportMap(&customHidReportDescriptor[0], hidReportDescriptorSize);

    // Set manufacturer info
    BleCompositeHIDInstance->_hid->setManufacturer(BleCompositeHIDInstance->deviceManufacturer);

    // Create device UUID
    NimBLEService *pService = pServer->getServiceByUUID(SERVICE_UUID_DEVICE_INFORMATION);
	
    // Create characteristics
	BLECharacteristic* pCharacteristic_Model_Number = pService->createCharacteristic(
      CHARACTERISTIC_UUID_MODEL_NUMBER,
      NIMBLE_PROPERTY::READ
    );
    pCharacteristic_Model_Number->setValue(modelNumber);
	
	BLECharacteristic* pCharacteristic_Software_Revision = pService->createCharacteristic(
      CHARACTERISTIC_UUID_SOFTWARE_REVISION,
      NIMBLE_PROPERTY::READ
    );
    pCharacteristic_Software_Revision->setValue(softwareRevision);
	
	BLECharacteristic* pCharacteristic_Serial_Number = pService->createCharacteristic(
      CHARACTERISTIC_UUID_SERIAL_NUMBER,
      NIMBLE_PROPERTY::READ
    );
    pCharacteristic_Serial_Number->setValue(serialNumber);
	
	BLECharacteristic* pCharacteristic_Firmware_Revision = pService->createCharacteristic(
      CHARACTERISTIC_UUID_FIRMWARE_REVISION,
      NIMBLE_PROPERTY::READ
    );
    pCharacteristic_Firmware_Revision->setValue(firmwareRevision);
	
	BLECharacteristic* pCharacteristic_Hardware_Revision = pService->createCharacteristic(
      CHARACTERISTIC_UUID_HARDWARE_REVISION,
      NIMBLE_PROPERTY::READ
    );
    pCharacteristic_Hardware_Revision->setValue(hardwareRevision);

    // BLECharacteristic* pCharacteristic_System_ID = pService->createCharacteristic(
    //   CHARACTERISTIC_UUID_SYSTEM_ID,
    //   NIMBLE_PROPERTY::READ
    // );
    // pCharacteristic_Hardware_Revision->setValue();

    // Set PnP IDs
    BleCompositeHIDInstance->_hid->setPnp(vidSource, vid, pid, guidVersion);
    BleCompositeHIDInstance->_hid->setHidInfo(0x00, 0x01);

    // NimBLEDevice::setSecurityAuth(BLE_SM_PAIR_AUTHREQ_BOND);  //BLE_SM_PAIR_AUTHREQ_SC
    // [HID-Bridge patch] Secure Connections + bonding, no MITM.
    // Legacy pairing is what macOS chokes on for HID peripherals: it keeps the
    // "connecting..." spinner forever instead of completing the link. There is
    // no display or keypad here, so Just Works (SC, no MITM) is the right mode.
    NimBLEDevice::setSecurityAuth(true, false, true); // bonding, no MITM, SC

    // Call onStarted on derived class instances
    BleCompositeHIDInstance->onStarted(pServer);

    // [HID-Bridge patch] Register the HID services with the GATT stack.
    //
    // NimBLEServer::start() - reached from NimBLEAdvertising::start() - only
    // registers services that were started beforehand and silently skips the
    // rest ("Service XX is not started"). Nothing in this library ever called
    // startServices(), so the peripheral happily advertised the HID UUID and
    // accepted a bonded connection while its GATT database stayed empty. The
    // host then finds no HID service, never creates an input device, and the
    // reports go nowhere - symptom: "paired, connected, but nothing types".
    BleCompositeHIDInstance->_hid->startServices();

    // Start BLE advertisement
    NimBLEAdvertising *pAdvertising = pServer->getAdvertising();
    // [HID-Bridge patch] Fast advertising: 20 ms (0x20 * 0.625 ms).
    // NimBLEAdvertising's params are zero-initialised, so the interval was left
    // at 0 and the controller fell back to its own much slower default. A slow
    // interval means macOS's scan window can repeatedly miss the packet, which
    // looks exactly like "the device is there but cannot be connected".
    pAdvertising->setMinInterval(0x20);
    pAdvertising->setMaxInterval(0x20);
    pAdvertising->setAppearance(hidType);
    pAdvertising->setName(BleCompositeHIDInstance->deviceName);
    pAdvertising->addServiceUUID(BleCompositeHIDInstance->_hid->getHidService()->getUUID());
    pAdvertising->start();
    ESP_LOGD(LOG_TAG, "Advertising started!");

    // Update battery
    BleCompositeHIDInstance->_hid->setBatteryLevel(BleCompositeHIDInstance->batteryLevel);

    // Start timed auto send for deferred reports
    if(BleCompositeHIDInstance->_configuration.getQueuedSending()){
        xTaskCreate(BleCompositeHIDInstance->timedSendDeferredReports, "autoSend", 20000, (void *)BleCompositeHIDInstance, 5, &BleCompositeHIDInstance->_autoSendTaskHandle);
    }

    // Wait to let the server start up
    vTaskDelay(portMAX_DELAY);
}
