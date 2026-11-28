/**
  ******************************************************************************
  * @file    wifi_credentials.example.h
  * @brief   Network profiles (Wi-Fi + MQTT broker address) for the
  *          B-L475E-IOT01A board (STM32L475)
  * @authors Eya Badri (3GE)
  *
  * Copy this file to 'wifi_credentials.h' and fill in your real credentials.
  * 'wifi_credentials.h' is excluded from version control (.gitignore).
  *
  * For each profile:
  *   WIFI_SSID       : network name (2.4 GHz only - ISM43362 limitation)
  *   WIFI_PASSWORD   : WPA2 key ("" for open networks)
  *   WIFI_SECURITY   : WIFI_ECN_OPEN or WIFI_ECN_WPA2_PSK
  *   WIFI_GATEWAY_IP : default gateway (used for ping test)
  *   BROKER_IP       : IPv4 address of the PC running Mosquitto
  *                     (find it with 'ipconfig' on the PC)
  ******************************************************************************
  */
#ifndef WIFI_CREDENTIALS_H
#define WIFI_CREDENTIALS_H

#include "wifi.h"

/* Active profile selection:
 * 1 = University open network (e.g. ENIT)
 * 2 = Home router / ISP box (2.4 GHz WPA2)
 * 3 = Android mobile hotspot (demo / presentation)
 * 4 = iPhone hotspot (WPA2)
 * 5 = Instructor's network (WPA2)
 */
#define WIFI_PROFILE  1

#if WIFI_PROFILE == 1              /* University: open network */
    #define WIFI_SSID        "University_WiFi"
    #define WIFI_PASSWORD    ""
    #define WIFI_SECURITY    WIFI_ECN_OPEN
    #define WIFI_GATEWAY_IP  {10, 0, 0, 1}
    #define BROKER_IP        {10, 0, 0, 100}            /* adapt to your setup */

#elif WIFI_PROFILE == 2            /* Home router (2.4 GHz WPA2) */
    #define WIFI_SSID        "YOUR_HOME_SSID_2.4G"
    #define WIFI_PASSWORD    "YOUR_WPA2_PASSWORD"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {192, 168, 1, 1}
    #define BROKER_IP        {192, 168, 1, 100}         /* PC IP on home LAN */

#elif WIFI_PROFILE == 3            /* Android mobile hotspot (demo) */
    #define WIFI_SSID        "My_Hotspot"
    #define WIFI_PASSWORD    "hotspot_password"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {192, 168, 43, 1}
    #define BROKER_IP        {192, 168, 43, 100}        /* PC IP on hotspot */

#elif WIFI_PROFILE == 4            /* iPhone hotspot */
    #define WIFI_SSID        "My_iPhone"
    #define WIFI_PASSWORD    "iphone_password"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {172, 20, 10, 1}
    #define BROKER_IP        {172, 20, 10, 2}           /* adapt */

#elif WIFI_PROFILE == 5            /* Instructor's / lab network */
    #define WIFI_SSID        "LAB_SSID"
    #define WIFI_PASSWORD    "LAB_PASSWORD"
    #define WIFI_SECURITY    WIFI_ECN_WPA2_PSK
    #define WIFI_GATEWAY_IP  {192, 168, 1, 1}
    #define BROKER_IP        {192, 168, 1, 100}         /* adapt */

#else
    #error "Invalid WIFI_PROFILE selected"
#endif

#define BROKER_PORT  1883

/* Optional MQTT authentication.
 * Uncomment these two lines if the broker is started with
 * mosquitto_auth.conf (allow_anonymous false + password_file).
 * Create the account on the PC with:
 *   mosquitto_passwd -c passwords.txt stm32l475
 */
/* #define MQTT_USERNAME  "stm32l475" */
/* #define MQTT_PASSWORD  "your_mqtt_password" */

#endif /* WIFI_CREDENTIALS_H */
