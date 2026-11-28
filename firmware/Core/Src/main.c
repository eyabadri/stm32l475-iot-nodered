/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Télémétrie IoT STM32L475 - Projet Réseaux Locaux (RL)
  * @authors        : Eya Badri, Sabrine Masmoudi, Sarra Mihoub (3GE)
  * @details        : Acquisition périodique des capteurs environnementaux
  *                   (HTS221 : température/humidité, LPS22HB : pression) et de
  *                   la centrale inertielle (LSM6DSL : détection de secousses).
  *                   Transmission via le module Wi-Fi Inventek ISM43362 en
  *                   MQTT 3.1.1 (trames construites à la main).
  *
  *                   Robustesse :
  *                   - machine d'états réseau Wi-Fi -> TCP -> MQTT avec
  *                     reconnexion automatique toutes les 5 s ;
  *                   - Last Will (LWT) : le broker publie "offline" sur /etat
  *                     si la carte disparaît ; la carte publie "online" (retenu)
  *                     à chaque connexion ;
  *                   - watchdog indépendant (IWDG, ~32 s) ;
  *                   - LED2 : allumée = MQTT connecté, clignote = hors ligne ;
  *                   - cadence de publication fixe de 1 s (HAL_GetTick).
  *
  *                   Topics publiés : /temperature, /humidite, /pression,
  *                   /secousse (amplitude en mg), /etat (online/offline).
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <string.h>
#include "wifi.h"
#include "wifi_credentials.h"
#include "stm32l475e_iot01_tsensor.h"
#include "stm32l475e_iot01_hsensor.h"
#include "stm32l475e_iot01_psensor.h"
#include "stm32l475e_iot01_accelero.h"
#include "stm32l475e_iot01_gyro.h"
#include "stm32l475e_iot01_magneto.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef enum
{
  NET_WIFI_DOWN = 0,   /* pas associé au point d'accès            */
  NET_TCP_DOWN,        /* associé, mais pas de session MQTT        */
  NET_MQTT_UP          /* socket TCP ouvert et CONNACK accepté     */
} NetState_t;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define MOTION_ENABLED       1      /* 0 = ne pas utiliser les capteurs inertiels      */
#define WIFI_ENABLED         1      /* 0 = pas de Wi-Fi : affichage série uniquement  */

/* Secousse détectée si |a|^2 > (1,5 g)^2, en mg^2. Au repos |a|^2 ~ 1 000 000. */
#define SHAKE_THRESHOLD_MG2  2250000UL
#define SHAKE_HOLD_MS        1000U  /* une seule alerte par seconde au maximum     */

#define SENSOR_PERIOD_MS     1000U  /* période de publication T/H/P                */
#define MOTION_PERIOD_MS     50U    /* période de lecture de l'accéléromètre       */
#define NET_RETRY_MS         5000U  /* délai entre deux tentatives de reconnexion  */
#define TCP_FAILS_BEFORE_WIFI_RESET 3U

#define MQTT_CLIENT_ID       "stm32l475"
#define MQTT_KEEPALIVE_S     60U
#define MQTT_SOCKET          0U
#define MQTT_TIMEOUT_MS      2000U

#define TOPIC_TEMPERATURE    "/temperature"
#define TOPIC_HUMIDITE       "/humidite"
#define TOPIC_PRESSION       "/pression"
#define TOPIC_SECOUSSE       "/secousse"
#define TOPIC_ETAT           "/etat"
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
DFSDM_Channel_HandleTypeDef hdfsdm1_channel1;

I2C_HandleTypeDef hi2c2;

QSPI_HandleTypeDef hqspi;

SPI_HandleTypeDef hspi3;

UART_HandleTypeDef huart1;
UART_HandleTypeDef huart3;

PCD_HandleTypeDef hpcd_USB_OTG_FS;

/* USER CODE BEGIN PV */
static char msg[160];                       /* tampon des messages console  */
static NetState_t net_state = NET_WIFI_DOWN;
static uint32_t   net_next_try = 0;         /* instant de la prochaine tentative */
static uint32_t   tcp_fail_count = 0;
static uint8_t    wifi_module_ok = 0;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DFSDM1_Init(void);
static void MX_I2C2_Init(void);
static void MX_QUADSPI_Init(void);
static void MX_SPI3_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USART3_UART_Init(void);
static void MX_USB_OTG_FS_PCD_Init(void);
/* USER CODE BEGIN PFP */
static void uart_print(const char *s);
static void watchdog_init(void);
static void watchdog_refresh(void);
static void led_update(void);
static uint32_t isqrt32(uint32_t x);
static uint8_t  wifi_module_init(void);
static uint8_t  wifi_join(void);
static void     net_task(void);
static void     net_lost(const char *reason);
static uint8_t  MQTT_Connect(void);
static uint8_t  MQTT_Publish(const char *topic, const char *payload, uint8_t retain);
static void     publish_sensors(void);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ======================== Utilitaires ==================================== */

static void uart_print(const char *s)
{
  HAL_UART_Transmit(&huart1, (uint8_t *)s, (uint16_t)strlen(s), HAL_MAX_DELAY);
}

/*
 * Watchdog indépendant (IWDG), cadencé par le LSI (~32 kHz) :
 * prescaler /256 et rechargement 4095 -> ~32 s. Le délai est volontairement
 * long car l'association Wi-Fi peut bloquer plusieurs secondes.
 * Programmation directe des registres (le module HAL IWDG n'est pas inclus).
 */
static void watchdog_init(void)
{
  DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_IWDG_STOP;  /* gelé pendant le débogage */
  IWDG->KR  = 0xCCCCU;                 /* démarrage du watchdog             */
  IWDG->KR  = 0x5555U;                 /* déverrouillage de PR et RLR       */
  IWDG->PR  = 6U;                      /* prescaler /256                    */
  IWDG->RLR = 4095U;                   /* valeur de rechargement maximale   */
  uint32_t t0 = HAL_GetTick();
  while ((IWDG->SR != 0U) && ((HAL_GetTick() - t0) < 100U)) { }
  IWDG->KR  = 0xAAAAU;                 /* premier rafraîchissement          */
}

static void watchdog_refresh(void)
{
  IWDG->KR = 0xAAAAU;
}

/* LED2 : allumée fixe = MQTT connecté ; clignotement 2 Hz = hors ligne. */
static void led_update(void)
{
  if (net_state == NET_MQTT_UP)
  {
    HAL_GPIO_WritePin(LED2_GPIO_Port, LED2_Pin, GPIO_PIN_SET);
  }
  else
  {
    HAL_GPIO_WritePin(LED2_GPIO_Port, LED2_Pin,
                      ((HAL_GetTick() / 250U) & 1U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
  }
}

/* Racine carrée entière (pour convertir |a|^2 en mg). */
static uint32_t isqrt32(uint32_t x)
{
  uint32_t r = 0, bit = 1UL << 30;
  while (bit > x) { bit >>= 2; }
  while (bit != 0U)
  {
    if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; }
    else              { r >>= 1; }
    bit >>= 2;
  }
  return r;
}

/* ======================== Client MQTT 3.1.1 ============================== */

/* Encodage de la "Remaining Length" (1 à 4 octets, 7 bits par octet). */
static uint16_t mqtt_encode_len(uint8_t *buf, uint32_t len)
{
  uint16_t n = 0;
  do
  {
    uint8_t b = (uint8_t)(len % 128U);
    len /= 128U;
    if (len > 0U) { b |= 0x80U; }
    buf[n++] = b;
  } while ((len > 0U) && (n < 4U));
  return n;
}

/* Écrit une chaîne MQTT : longueur sur 2 octets (big-endian) + caractères. */
static uint16_t mqtt_put_string(uint8_t *buf, const char *s)
{
  uint16_t l = (uint16_t)strlen(s);
  buf[0] = (uint8_t)(l >> 8);
  buf[1] = (uint8_t)(l & 0xFFU);
  memcpy(&buf[2], s, l);
  return (uint16_t)(2U + l);
}

static uint8_t mqtt_send(const uint8_t *pkt, uint16_t len)
{
  uint16_t sent = 0;
  if (WIFI_SendData(MQTT_SOCKET, pkt, len, &sent, MQTT_TIMEOUT_MS) != WIFI_STATUS_OK)
  {
    return 0;
  }
  return (sent == len) ? 1U : 0U;
}

/*
 * Trame CONNECT avec Last Will :
 *   drapeaux 0x26 = Will Retain (0x20) | Will Flag (0x04) | Clean Session (0x02)
 *   charge utile  = ClientID, Will Topic "/etat", Will Message "offline".
 * Si la carte disparaît sans DISCONNECT (coupure, reset), le broker publie
 * lui-même "offline" sur /etat après 1,5 x KeepAlive.
 * Retourne 1 si le CONNACK indique "connexion acceptée".
 */
static uint8_t MQTT_Connect(void)
{
  uint8_t var[160];
  uint16_t v = 0;
  uint8_t flags = 0x26;                           /* Will Retain | Will | Clean */
#if defined(MQTT_USERNAME) && defined(MQTT_PASSWORD)
  flags |= 0xC0;                                  /* User Name + Password    */
#endif

  /* En-tête variable */
  v += mqtt_put_string(&var[v], "MQTT");          /* nom du protocole        */
  var[v++] = 0x04;                                /* niveau 4 = MQTT 3.1.1   */
  var[v++] = flags;                               /* drapeaux (voir ci-dessus) */
  var[v++] = (uint8_t)(MQTT_KEEPALIVE_S >> 8);
  var[v++] = (uint8_t)(MQTT_KEEPALIVE_S & 0xFFU);
  /* Charge utile (ordre imposé par la norme) */
  v += mqtt_put_string(&var[v], MQTT_CLIENT_ID);
  v += mqtt_put_string(&var[v], TOPIC_ETAT);      /* Will Topic              */
  v += mqtt_put_string(&var[v], "offline");       /* Will Message            */
#if defined(MQTT_USERNAME) && defined(MQTT_PASSWORD)
  v += mqtt_put_string(&var[v], MQTT_USERNAME);
  v += mqtt_put_string(&var[v], MQTT_PASSWORD);
#endif

  uint8_t pkt[168];
  uint16_t n = 0;
  pkt[n++] = 0x10;                                /* type CONNECT            */
  n += mqtt_encode_len(&pkt[n], v);
  memcpy(&pkt[n], var, v);
  n += v;

  if (!mqtt_send(pkt, n))
  {
    uart_print("MQTT: CONNECT not sent\r\n");
    return 0;
  }

  /* CONNACK attendu : 20 02 00 00 (dernier octet = code retour, 0 = accepté) */
  uint8_t rx[4] = {0};
  uint16_t got = 0;
  WIFI_ReceiveData(MQTT_SOCKET, rx, sizeof(rx), &got, MQTT_TIMEOUT_MS);
  if ((got >= 4U) && (rx[0] == 0x20U) && (rx[3] == 0x00U))
  {
    uart_print("MQTT: Connected to broker!\r\n");
    return 1;
  }
  snprintf(msg, sizeof(msg), "MQTT: Connect failed (got %u bytes, code %u)\r\n",
           (unsigned)got, (unsigned)rx[3]);
  uart_print(msg);
  return 0;
}

/*
 * Trame PUBLISH en QoS 0 (pas d'identifiant de paquet) :
 *   octet 0 = 0x30 | retain ; longueur restante ; topic ; charge utile.
 * Retourne 1 si la trame a été entièrement transmise au module Wi-Fi.
 */
static uint8_t MQTT_Publish(const char *topic, const char *payload, uint8_t retain)
{
  uint8_t pkt[128];
  uint32_t tlen = strlen(topic);
  uint32_t plen = strlen(payload);
  uint32_t rem  = 2U + tlen + plen;

  if (rem + 5U > sizeof(pkt))                      /* protection du tampon    */
  {
    return 0;
  }
  uint16_t n = 0;
  pkt[n++] = (uint8_t)(0x30U | (retain ? 0x01U : 0x00U));
  n += mqtt_encode_len(&pkt[n], rem);
  n += mqtt_put_string(&pkt[n], topic);
  memcpy(&pkt[n], payload, plen);
  n += (uint16_t)plen;

  return mqtt_send(pkt, n);
}

/* ======================== Gestion du réseau ============================== */

/* Initialisation du module, affichage version/MAC et scan des réseaux. */
static uint8_t wifi_module_init(void)
{
  char fw[24] = "?";
  uint8_t mac[6] = {0};

  uart_print("WiFi: init module...\r\n");
  if (WIFI_Init() != WIFI_STATUS_OK)
  {
    uart_print("WiFi: module init FAILED\r\n");
    return 0;
  }
  WIFI_GetModuleFwRevision(fw, sizeof(fw));
  WIFI_GetMAC_Address(mac, sizeof(mac));
  snprintf(msg, sizeof(msg),
           "WiFi: module OK, fw=%s, MAC=%02X:%02X:%02X:%02X:%02X:%02X\r\n",
           fw, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  uart_print(msg);

  /* Scan : quels réseaux le module voit-il ? */
  static WIFI_APs_t aps;
  int found = 0;
  memset(&aps, 0, sizeof(aps));
  if (WIFI_ListAccessPoints(&aps, 10) == WIFI_STATUS_OK)
  {
    snprintf(msg, sizeof(msg), "WiFi: scan found %d networks\r\n", (int)aps.count);
    uart_print(msg);
    for (int i = 0; (i < aps.count) && (i < 10); i++)
    {
      int is_target = (strcmp(aps.ap[i].SSID, WIFI_SSID) == 0);
      if (is_target) { found = 1; }
      snprintf(msg, sizeof(msg), "  [%d] %-24.24s ch=%2d rssi=%d ecn=%d%s\r\n",
               i, aps.ap[i].SSID, (int)aps.ap[i].Channel,
               (int)aps.ap[i].RSSI, (int)aps.ap[i].Ecn,
               is_target ? "  <-- target" : "");
      uart_print(msg);
    }
    snprintf(msg, sizeof(msg), "WiFi: target %s %s in the scan\r\n",
             WIFI_SSID, found ? "IS" : "is NOT");
    uart_print(msg);
  }
  else
  {
    uart_print("WiFi: scan FAILED\r\n");
  }
  return 1;
}

/* Association au point d'accès, puis affichage de l'IP et ping de la passerelle. */
static uint8_t wifi_join(void)
{
  snprintf(msg, sizeof(msg), "WiFi: joining %s ...\r\n", WIFI_SSID);
  uart_print(msg);

  watchdog_refresh();
  uint32_t t0 = HAL_GetTick();
  WIFI_Status_t js = WIFI_Connect(WIFI_SSID, WIFI_PASSWORD, WIFI_SECURITY);
  uint32_t dt = HAL_GetTick() - t0;
  watchdog_refresh();

  snprintf(msg, sizeof(msg), "WiFi: WIFI_Connect returned %d after %lu ms (0 = OK)\r\n",
           (int)js, (unsigned long)dt);
  uart_print(msg);
  if (js != WIFI_STATUS_OK)
  {
    return 0;
  }

  uint8_t ip[4] = {0};
  int32_t rtt[3] = {0};
  const uint8_t gateway[4] = WIFI_GATEWAY_IP;

  uart_print("WiFi: joined\r\n");
  if (WIFI_GetIP_Address(ip, sizeof(ip)) == WIFI_STATUS_OK)
  {
    snprintf(msg, sizeof(msg), "WiFi: board IP = %d.%d.%d.%d\r\n", ip[0], ip[1], ip[2], ip[3]);
    uart_print(msg);
  }
  WIFI_Status_t st = WIFI_Ping(gateway, 3, 200, rtt);
  snprintf(msg, sizeof(msg), "WiFi: ping gateway status=%d rtt=%ld/%ld/%ld\r\n",
           (int)st, (long)rtt[0], (long)rtt[1], (long)rtt[2]);
  uart_print(msg);
  return 1;
}

/* Perte de la session MQTT : fermeture du socket et nouvelle tentative plus tard. */
static void net_lost(const char *reason)
{
  snprintf(msg, sizeof(msg), "NET: connection lost (%s), retry in %lu s\r\n",
           reason, (unsigned long)(NET_RETRY_MS / 1000U));
  uart_print(msg);
  WIFI_CloseClientConnection(MQTT_SOCKET);
  net_state = NET_TCP_DOWN;
  net_next_try = HAL_GetTick() + NET_RETRY_MS;
}

/*
 * Machine d'états réseau, appelée à chaque tour de boucle.
 *   NET_WIFI_DOWN : association au point d'accès ;
 *   NET_TCP_DOWN  : ouverture du socket TCP puis CONNECT MQTT ;
 *                   après 3 échecs, on refait l'association Wi-Fi ;
 *   NET_MQTT_UP   : rien à faire (une erreur d'envoi ramène à NET_TCP_DOWN).
 * Les tentatives sont espacées de NET_RETRY_MS.
 */
static void net_task(void)
{
  if (net_state == NET_MQTT_UP)
  {
    return;
  }
  if ((int32_t)(HAL_GetTick() - net_next_try) < 0)
  {
    return;                                       /* pas encore l'heure      */
  }
  net_next_try = HAL_GetTick() + NET_RETRY_MS;

  if (!wifi_module_ok)
  {
    wifi_module_ok = wifi_module_init();
    if (!wifi_module_ok) { return; }
  }

  if (net_state == NET_WIFI_DOWN)
  {
    if (!wifi_join()) { return; }
    net_state = NET_TCP_DOWN;
    tcp_fail_count = 0;
  }

  /* net_state == NET_TCP_DOWN */
  uint8_t broker_ip[4] = BROKER_IP;   /* défini par profil dans wifi_credentials.h */
  watchdog_refresh();
  if (WIFI_OpenClientConnection(MQTT_SOCKET, WIFI_TCP_PROTOCOL, "broker",
                                broker_ip, BROKER_PORT, 0) == WIFI_STATUS_OK)
  {
    snprintf(msg, sizeof(msg), "WiFi: TCP connected to broker %d.%d.%d.%d:%d\r\n",
             broker_ip[0], broker_ip[1], broker_ip[2], broker_ip[3], BROKER_PORT);
    uart_print(msg);
    if (MQTT_Connect() && MQTT_Publish(TOPIC_ETAT, "online", 1U))
    {
      net_state = NET_MQTT_UP;
      tcp_fail_count = 0;
      return;
    }
    WIFI_CloseClientConnection(MQTT_SOCKET);
  }
  else
  {
    uart_print("WiFi: TCP connect FAILED\r\n");
  }

  if (++tcp_fail_count >= TCP_FAILS_BEFORE_WIFI_RESET)
  {
    uart_print("NET: too many failures, re-joining Wi-Fi\r\n");
    WIFI_Disconnect();
    net_state = NET_WIFI_DOWN;
    tcp_fail_count = 0;
  }
}

/* ======================== Mesures ======================================== */

/* Lecture T/H/P, affichage console et publication sur les trois topics. */
static void publish_sensors(void)
{
  float temp  = BSP_TSENSOR_ReadTemp();
  float hum   = BSP_HSENSOR_ReadHumidity();
  float press = BSP_PSENSOR_ReadPressure();

  /* Formatage en entiers (évite le support printf des flottants) */
  int32_t t100 = (int32_t)(temp * 100.0f);
  int32_t h100 = (int32_t)(hum * 100.0f);
  int32_t p10  = (int32_t)(press * 10.0f);
  const char *sign = (t100 < 0) ? "-" : "";
  if (t100 < 0) { t100 = -t100; }

  char t_str[16], h_str[16], p_str[16];
  snprintf(t_str, sizeof(t_str), "%s%ld.%02ld", sign, (long)(t100 / 100), (long)(t100 % 100));
  snprintf(h_str, sizeof(h_str), "%ld.%02ld", (long)(h100 / 100), (long)(h100 % 100));
  snprintf(p_str, sizeof(p_str), "%ld.%01ld", (long)(p10 / 10), (long)(p10 % 10));

  snprintf(msg, sizeof(msg), "T=%s C | H=%s %% | P=%s hPa%s\r\n",
           t_str, h_str, p_str, (net_state == NET_MQTT_UP) ? "" : "  (offline)");
  uart_print(msg);

  if (net_state == NET_MQTT_UP)
  {
    if (!MQTT_Publish(TOPIC_TEMPERATURE, t_str, 0U) ||
        !MQTT_Publish(TOPIC_HUMIDITE,    h_str, 0U) ||
        !MQTT_Publish(TOPIC_PRESSION,    p_str, 0U))
    {
      net_lost("publish failed");
    }
  }
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DFSDM1_Init();
  MX_I2C2_Init();
  MX_QUADSPI_Init();
  MX_SPI3_Init();
  MX_USART1_UART_Init();
  MX_USART3_UART_Init();
  MX_USB_OTG_FS_PCD_Init();
  /* USER CODE BEGIN 2 */
  uart_print("\r\nHELLO FROM STM32L475!\r\n");
  if (RCC->CSR & RCC_CSR_IWDGRSTF)
  {
    uart_print("*** Reset caused by the watchdog ***\r\n");
  }
  __HAL_RCC_CLEAR_RESET_FLAGS();

  /* Initialisation des capteurs (0 = OK) */
  uint32_t st_t = BSP_TSENSOR_Init();
  uint32_t st_h = BSP_HSENSOR_Init();
  uint32_t st_p = BSP_PSENSOR_Init();
#if MOTION_ENABLED
  uint32_t st_a = BSP_ACCELERO_Init();
  uint32_t st_g = BSP_GYRO_Init();
  uint32_t st_m = BSP_MAGNETO_Init();
  snprintf(msg, sizeof(msg), "Motion Init: ACC=%lu GYR=%lu MAG=%lu (0 = OK)\r\n",
           (unsigned long)st_a, (unsigned long)st_g, (unsigned long)st_m);
  uart_print(msg);
#else
  uart_print("Motion sensors DISABLED (MOTION_ENABLED = 0)\r\n");
#endif
  snprintf(msg, sizeof(msg), "Sensor Init: T=%lu H=%lu P=%lu\r\n",
           (unsigned long)st_t, (unsigned long)st_h, (unsigned long)st_p);
  uart_print(msg);

  watchdog_init();
  net_next_try = HAL_GetTick();

  uint32_t next_sensor = HAL_GetTick() + SENSOR_PERIOD_MS;
  uint32_t next_motion = HAL_GetTick();
#if MOTION_ENABLED
  uint32_t shake_until = 0;
  int32_t ax = 0, ay = 0, az = 0;
#endif
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    watchdog_refresh();
    led_update();

#if WIFI_ENABLED
    net_task();                                   /* (re)connexion si besoin */
#endif

#if MOTION_ENABLED
    /* --- Partie rapide (50 ms) : accéléromètre et détection de secousse --- */
    if ((int32_t)(HAL_GetTick() - next_motion) >= 0)
    {
      next_motion += MOTION_PERIOD_MS;
      int16_t acc[3];
      BSP_ACCELERO_AccGetXYZ(acc);
      ax = acc[0]; ay = acc[1]; az = acc[2];
      uint32_t m2 = (uint32_t)(ax * ax + ay * ay + az * az);

      if ((m2 > SHAKE_THRESHOLD_MG2) && ((int32_t)(HAL_GetTick() - shake_until) >= 0))
      {
        char amp[12];
        snprintf(amp, sizeof(amp), "%lu", (unsigned long)isqrt32(m2));   /* en mg */
        snprintf(msg, sizeof(msg), "*** SHAKE detected (|a| = %s mg) ***\r\n", amp);
        uart_print(msg);
        if ((net_state == NET_MQTT_UP) && !MQTT_Publish(TOPIC_SECOUSSE, amp, 0U))
        {
          net_lost("publish failed");
        }
        shake_until = HAL_GetTick() + SHAKE_HOLD_MS;
      }
    }
#endif

    /* --- Partie lente (cadence fixe de 1 s) : T, H, P --- */
    if ((int32_t)(HAL_GetTick() - next_sensor) >= 0)
    {
      next_sensor += SENSOR_PERIOD_MS;
      if ((int32_t)(HAL_GetTick() - next_sensor) >= 0)
      {
        next_sensor = HAL_GetTick() + SENSOR_PERIOD_MS;   /* retard (reconnexion) : on recale */
      }
      publish_sensors();

#if MOTION_ENABLED
      float gyro[3];
      int16_t mag[3];
      BSP_GYRO_GetXYZ(gyro);
      BSP_MAGNETO_GetXYZ(mag);
      snprintf(msg, sizeof(msg),
               "ACC[mg] x=%d y=%d z=%d | GYR[dps] x=%d y=%d z=%d | MAG[mG] x=%d y=%d z=%d\r\n",
               (int)ax, (int)ay, (int)az,
               (int)(gyro[0] / 1000.0f), (int)(gyro[1] / 1000.0f), (int)(gyro[2] / 1000.0f),
               (int)mag[0], (int)mag[1], (int)mag[2]);
      uart_print(msg);
#endif
    }

    HAL_Delay(5);
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure LSE Drive Capability
  */
  HAL_PWR_EnableBkUpAccess();
  __HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_LOW);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_LSE|RCC_OSCILLATORTYPE_MSI;
  RCC_OscInitStruct.LSEState = RCC_LSE_ON;
  RCC_OscInitStruct.MSIState = RCC_MSI_ON;
  RCC_OscInitStruct.MSICalibrationValue = 0;
  RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_6;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_MSI;
  RCC_OscInitStruct.PLL.PLLM = 1;
  RCC_OscInitStruct.PLL.PLLN = 40;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV7;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }

  /** Enable MSI Auto calibration
  */
  HAL_RCCEx_EnableMSIPLLMode();
}

/**
  * @brief DFSDM1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_DFSDM1_Init(void)
{

  hdfsdm1_channel1.Instance = DFSDM1_Channel1;
  hdfsdm1_channel1.Init.OutputClock.Activation = ENABLE;
  hdfsdm1_channel1.Init.OutputClock.Selection = DFSDM_CHANNEL_OUTPUT_CLOCK_SYSTEM;
  hdfsdm1_channel1.Init.OutputClock.Divider = 2;
  hdfsdm1_channel1.Init.Input.Multiplexer = DFSDM_CHANNEL_EXTERNAL_INPUTS;
  hdfsdm1_channel1.Init.Input.DataPacking = DFSDM_CHANNEL_STANDARD_MODE;
  hdfsdm1_channel1.Init.Input.Pins = DFSDM_CHANNEL_FOLLOWING_CHANNEL_PINS;
  hdfsdm1_channel1.Init.SerialInterface.Type = DFSDM_CHANNEL_SPI_RISING;
  hdfsdm1_channel1.Init.SerialInterface.SpiClock = DFSDM_CHANNEL_SPI_CLOCK_INTERNAL;
  hdfsdm1_channel1.Init.Awd.FilterOrder = DFSDM_CHANNEL_FASTSINC_ORDER;
  hdfsdm1_channel1.Init.Awd.Oversampling = 1;
  hdfsdm1_channel1.Init.Offset = 0;
  hdfsdm1_channel1.Init.RightBitShift = 0x00;
  if (HAL_DFSDM_ChannelInit(&hdfsdm1_channel1) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief I2C2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C2_Init(void)
{

  hi2c2.Instance = I2C2;
  hi2c2.Init.Timing = 0x10D19CE4;
  hi2c2.Init.OwnAddress1 = 0;
  hi2c2.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c2.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c2.Init.OwnAddress2 = 0;
  hi2c2.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c2.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c2.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c2) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c2, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c2, 0) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief QUADSPI Initialization Function
  * @param None
  * @retval None
  */
static void MX_QUADSPI_Init(void)
{

  /* QUADSPI parameter configuration*/
  hqspi.Instance = QUADSPI;
  hqspi.Init.ClockPrescaler = 2;
  hqspi.Init.FifoThreshold = 4;
  hqspi.Init.SampleShifting = QSPI_SAMPLE_SHIFTING_HALFCYCLE;
  hqspi.Init.FlashSize = 23;
  hqspi.Init.ChipSelectHighTime = QSPI_CS_HIGH_TIME_1_CYCLE;
  hqspi.Init.ClockMode = QSPI_CLOCK_MODE_0;
  if (HAL_QSPI_Init(&hqspi) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief SPI3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI3_Init(void)
{

  /* SPI3 parameter configuration*/
  hspi3.Instance = SPI3;
  hspi3.Init.Mode = SPI_MODE_MASTER;
  hspi3.Init.Direction = SPI_DIRECTION_2LINES;
  hspi3.Init.DataSize = SPI_DATASIZE_4BIT;
  hspi3.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi3.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi3.Init.NSS = SPI_NSS_SOFT;
  hspi3.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;
  hspi3.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi3.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi3.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi3.Init.CRCPolynomial = 7;
  hspi3.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
  hspi3.Init.NSSPMode = SPI_NSS_PULSE_ENABLE;
  if (HAL_SPI_Init(&hspi3) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  huart1.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief USART3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART3_UART_Init(void)
{

  huart3.Instance = USART3;
  huart3.Init.BaudRate = 115200;
  huart3.Init.WordLength = UART_WORDLENGTH_8B;
  huart3.Init.StopBits = UART_STOPBITS_1;
  huart3.Init.Parity = UART_PARITY_NONE;
  huart3.Init.Mode = UART_MODE_TX_RX;
  huart3.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart3.Init.OverSampling = UART_OVERSAMPLING_16;
  huart3.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart3.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart3) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief USB_OTG_FS Initialization Function
  * @param None
  * @retval None
  */
static void MX_USB_OTG_FS_PCD_Init(void)
{

  hpcd_USB_OTG_FS.Instance = USB_OTG_FS;
  hpcd_USB_OTG_FS.Init.dev_endpoints = 6;
  hpcd_USB_OTG_FS.Init.speed = PCD_SPEED_FULL;
  hpcd_USB_OTG_FS.Init.phy_itface = PCD_PHY_EMBEDDED;
  hpcd_USB_OTG_FS.Init.Sof_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.low_power_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.lpm_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.battery_charging_enable = DISABLE;
  hpcd_USB_OTG_FS.Init.use_dedicated_ep1 = DISABLE;
  hpcd_USB_OTG_FS.Init.vbus_sensing_enable = DISABLE;
  if (HAL_PCD_Init(&hpcd_USB_OTG_FS) != HAL_OK)
  {
    Error_Handler();
  }
  }

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
/* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOE, M24SR64_Y_RF_DISABLE_Pin|M24SR64_Y_GPO_Pin|ISM43362_RST_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, ARD_D10_Pin|SPBTLE_RF_RST_Pin|ARD_D9_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, ARD_D8_Pin|ISM43362_BOOT0_Pin|ISM43362_WAKEUP_Pin|LED2_Pin
                          |SPSGRF_915_SDN_Pin|ARD_D5_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOD, USB_OTG_FS_PWR_EN_Pin|PMOD_RESET_Pin|STSAFE_A100_RESET_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(SPBTLE_RF_SPI3_CSN_GPIO_Port, SPBTLE_RF_SPI3_CSN_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOC, VL53L0X_XSHUT_Pin|LED3_WIFI__LED4_BLE_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(SPSGRF_915_SPI3_CSN_GPIO_Port, SPSGRF_915_SPI3_CSN_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(ISM43362_SPI3_CSN_GPIO_Port, ISM43362_SPI3_CSN_Pin, GPIO_PIN_SET);

  /*Configure GPIO pins : M24SR64_Y_RF_DISABLE_Pin M24SR64_Y_GPO_Pin ISM43362_RST_Pin ISM43362_SPI3_CSN_Pin */
  GPIO_InitStruct.Pin = M24SR64_Y_RF_DISABLE_Pin|M24SR64_Y_GPO_Pin|ISM43362_RST_Pin|ISM43362_SPI3_CSN_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /*Configure GPIO pins : USB_OTG_FS_OVRCR_EXTI3_Pin SPSGRF_915_GPIO3_EXTI5_Pin SPBTLE_RF_IRQ_EXTI6_Pin ISM43362_DRDY_EXTI1_Pin */
  GPIO_InitStruct.Pin = USB_OTG_FS_OVRCR_EXTI3_Pin|SPSGRF_915_GPIO3_EXTI5_Pin|SPBTLE_RF_IRQ_EXTI6_Pin|ISM43362_DRDY_EXTI1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /*Configure GPIO pin : BUTTON_EXTI13_Pin */
  GPIO_InitStruct.Pin = BUTTON_EXTI13_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(BUTTON_EXTI13_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : ARD_A5_Pin ARD_A4_Pin ARD_A3_Pin ARD_A2_Pin
                           ARD_A1_Pin ARD_A0_Pin */
  GPIO_InitStruct.Pin = ARD_A5_Pin|ARD_A4_Pin|ARD_A3_Pin|ARD_A2_Pin
                          |ARD_A1_Pin|ARD_A0_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG_ADC_CONTROL;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : ARD_D1_Pin ARD_D0_Pin */
  GPIO_InitStruct.Pin = ARD_D1_Pin|ARD_D0_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF8_UART4;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pins : ARD_D10_Pin SPBTLE_RF_RST_Pin ARD_D9_Pin */
  GPIO_InitStruct.Pin = ARD_D10_Pin|SPBTLE_RF_RST_Pin|ARD_D9_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : ARD_D4_Pin */
  GPIO_InitStruct.Pin = ARD_D4_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF1_TIM2;
  HAL_GPIO_Init(ARD_D4_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : ARD_D7_Pin */
  GPIO_InitStruct.Pin = ARD_D7_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG_ADC_CONTROL;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(ARD_D7_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : ARD_D13_Pin ARD_D12_Pin ARD_D11_Pin */
  GPIO_InitStruct.Pin = ARD_D13_Pin|ARD_D12_Pin|ARD_D11_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF5_SPI1;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : ARD_D3_Pin */
  GPIO_InitStruct.Pin = ARD_D3_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(ARD_D3_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : ARD_D6_Pin */
  GPIO_InitStruct.Pin = ARD_D6_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG_ADC_CONTROL;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(ARD_D6_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : ARD_D8_Pin ISM43362_BOOT0_Pin ISM43362_WAKEUP_Pin LED2_Pin
                           SPSGRF_915_SDN_Pin ARD_D5_Pin SPSGRF_915_SPI3_CSN_Pin */
  GPIO_InitStruct.Pin = ARD_D8_Pin|ISM43362_BOOT0_Pin|ISM43362_WAKEUP_Pin|LED2_Pin
                          |SPSGRF_915_SDN_Pin|ARD_D5_Pin|SPSGRF_915_SPI3_CSN_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : LPS22HB_INT_DRDY_EXTI0_Pin LSM6DSL_INT1_EXTI11_Pin ARD_D2_Pin HTS221_DRDY_EXTI15_Pin
                           PMOD_IRQ_EXTI12_Pin */
  GPIO_InitStruct.Pin = LPS22HB_INT_DRDY_EXTI0_Pin|LSM6DSL_INT1_EXTI11_Pin|ARD_D2_Pin|HTS221_DRDY_EXTI15_Pin
                          |PMOD_IRQ_EXTI12_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pins : USB_OTG_FS_PWR_EN_Pin SPBTLE_RF_SPI3_CSN_Pin PMOD_RESET_Pin STSAFE_A100_RESET_Pin */
  GPIO_InitStruct.Pin = USB_OTG_FS_PWR_EN_Pin|SPBTLE_RF_SPI3_CSN_Pin|PMOD_RESET_Pin|STSAFE_A100_RESET_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pins : VL53L0X_XSHUT_Pin LED3_WIFI__LED4_BLE_Pin */
  GPIO_InitStruct.Pin = VL53L0X_XSHUT_Pin|LED3_WIFI__LED4_BLE_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : VL53L0X_GPIO1_EXTI7_Pin LSM3MDL_DRDY_EXTI8_Pin */
  GPIO_InitStruct.Pin = VL53L0X_GPIO1_EXTI7_Pin|LSM3MDL_DRDY_EXTI8_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pin : PMOD_SPI2_SCK_Pin */
  GPIO_InitStruct.Pin = PMOD_SPI2_SCK_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF5_SPI2;
  HAL_GPIO_Init(PMOD_SPI2_SCK_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : PMOD_UART2_CTS_Pin PMOD_UART2_RTS_Pin PMOD_UART2_TX_Pin PMOD_UART2_RX_Pin */
  GPIO_InitStruct.Pin = PMOD_UART2_CTS_Pin|PMOD_UART2_RTS_Pin|PMOD_UART2_TX_Pin|PMOD_UART2_RX_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF7_USART2;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pins : ARD_D15_Pin ARD_D14_Pin */
  GPIO_InitStruct.Pin = ARD_D15_Pin|ARD_D14_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_OD;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF4_I2C1;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI9_5_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

  HAL_NVIC_SetPriority(EXTI15_10_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

}

/* USER CODE BEGIN 4 */
extern SPI_HandleTypeDef hspi;   /* défini dans Drivers/WiFi/es_wifi_io.c */

/* Ligne "data ready" de l'ISM43362 = PE1 = EXTI1 */
void EXTI1_IRQHandler(void)
{
  HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_1);
}

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == GPIO_PIN_1)
  {
    SPI_WIFI_ISR();
  }
}

void SPI3_IRQHandler(void)
{
  HAL_SPI_IRQHandler(&hspi);     /* handle du driver Wi-Fi, pas hspi3 */
}
/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* Erreur fatale : LED2 clignote rapidement ; le watchdog redémarre la carte. */
  __disable_irq();
  while (1)
  {
    HAL_GPIO_TogglePin(LED2_GPIO_Port, LED2_Pin);
    for (volatile uint32_t i = 0; i < 400000U; i++) { }
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  (void)file;
  (void)line;
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
