#include "BleConnectionStatus.h"
#include "BLEHostConfiguration.h"
#include <Arduino.h>             // [HID-Bridge patch] Serial diagnostics
#include <NimBLEAdvertising.h>   // [HID-Bridge patch] needed to restart advertising
#include <NimBLEDevice.h>        // [HID-Bridge patch] NimBLEDevice::startSecurity()

BleConnectionStatus::BleConnectionStatus(void) : _configuration(nullptr)
{
}

void BleConnectionStatus::setConfiguration(const BLEHostConfiguration* config)
{
    _configuration = config;
}

void BleConnectionStatus::onConnect(NimBLEServer *pServer, NimBLEConnInfo& connInfo)
{
    uint16_t minInterval = 6;
    uint16_t maxInterval = 7;
    uint16_t latency = 0;
    uint16_t timeout = 600;
    
    if (_configuration) {
        minInterval = _configuration->getMinConnectionInterval();
        maxInterval = _configuration->getMaxConnectionInterval();
        latency = _configuration->getSlaveLatency();
        timeout = _configuration->getSupervisionTimeout();
    }

    pServer->updateConnParams(connInfo.getConnHandle(), minInterval, maxInterval, latency, timeout);

    // [HID-Bridge patch] Ask the host to bond the moment the link comes up.
    //
    // HID over GATT may only be used on an encrypted link, but nothing in this
    // library ever initiated security: the peripheral just waited for the host
    // to do it. macOS does not volunteer it from the GATT client side, so the
    // connection stayed unencrypted forever, no HID device was ever created and
    // the pairing row sat at "Not Connected" with no Connect button. A real
    // keyboard calls ble_gap_security_initiate() right after connect; so do we.
    int rc = 0;
    bool ok = NimBLEDevice::startSecurity(connInfo.getConnHandle(), &rc);
    Serial.printf("[SEC] onConnect ch=%u startSecurity ok=%d rc=%d\n",
                  (unsigned)connInfo.getConnHandle(), (int)ok, rc);
}

void BleConnectionStatus::onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason)
{
    this->connected = false;

    // [HID-Bridge patch] Re-advertise after a disconnect.
    //
    // NimBLE stops the advertisement as soon as a central connects and never
    // restarts it, so a single connection attempt - successful or not - left the
    // peripheral silent forever until a power cycle. From the host side that is
    // indistinguishable from the device having vanished: macOS keeps the row in
    // its paired list but shows no Connect button because the peripheral is no
    // longer advertising, and a second host (e.g. testing iPhone and Mac back to
    // back) can never connect at all.
    if (pServer != nullptr) {
        NimBLEAdvertising *adv = pServer->getAdvertising();
        if (adv != nullptr && !adv->isAdvertising()) {
            adv->start();
        }
    }
}

bool BleConnectionStatus::isConnected(){
    return this->connected;
}

void BleConnectionStatus::onAuthenticationComplete(NimBLEConnInfo& connInfo)
{
    this->connected = true;
    Serial.printf("[SEC] auth complete encrypted=%d bonded=%d\n",
                  (int)connInfo.isEncrypted(), (int)connInfo.isBonded());
}
