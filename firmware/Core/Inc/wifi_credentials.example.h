#ifndef WIFI_CREDENTIALS_H
#define WIFI_CREDENTIALS_H

#include "wifi.h"

#define WIFI_PROFILE  1

#if WIFI_PROFILE == 1
    #define WIFI_SSID        "University_WiFi"
    #define WIFI_PASSWORD    ""
    #define WIFI_SECURITY    WIFI_ECN_OPEN
    #define WIFI_GATEWAY_IP  {10, 0, 0, 1}
    #define BROKER_IP        {10, 0, 0, 100}

#elif WIFI_PROFILE == 2
    #define WIFI_SSID        "YOUR_HOME_SSID_2.4G"
    #define WIFI_PASSWORD    "YOUR_WPA2_PASSWORD"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {192, 168, 1, 1}
    #define BROKER_IP        {192, 168, 1, 100}

#elif WIFI_PROFILE == 3
    #define WIFI_SSID        "My_Hotspot"
    #define WIFI_PASSWORD    "hotspot_password"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {192, 168, 43, 1}
    #define BROKER_IP        {192, 168, 43, 100}

#elif WIFI_PROFILE == 4
    #define WIFI_SSID        "My_iPhone"
    #define WIFI_PASSWORD    "iphone_password"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {172, 20, 10, 1}
    #define BROKER_IP        {172, 20, 10, 2}

#elif WIFI_PROFILE == 5
    #define WIFI_SSID        "LAB_SSID"
    #define WIFI_PASSWORD    "LAB_PASSWORD"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {192, 168, 1, 1}
    #define BROKER_IP        {192, 168, 1, 100}

#else
    #error "Invalid WIFI_PROFILE selected"
#endif

#define BROKER_PORT  1883

/* #define MQTT_USERNAME  "stm32l475" */
/* #define MQTT_PASSWORD  "your_mqtt_password" */

#endif /* WIFI_CREDENTIALS_H */
