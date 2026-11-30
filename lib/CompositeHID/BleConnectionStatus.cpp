#include "BleConnectionStatus.h"
#include "BLEHostConfiguration.h"
#include <NimBLEAdvertising.h>   // [HID-Bridge patch] needed to restart advertising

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
}
