/* BlackBerry 10's Wi-Fi library as app/bb10/wifi.c asks it, for tools/test-wifi.c. */
#ifndef PC_WIFI_SERVICE_H
#define PC_WIFI_SERVICE_H
#include <stdbool.h>
#include <stdint.h>
enum { WIFI_BSSID_ADDR_LEN = 6, WIFI_MAX_SSID_BUFFER_LEN = 33 };
typedef enum { WIFI_SUCCESS = 0, WIFI_FAILURE = -1 } wifi_result_t;
typedef enum { WIFI_STATUS_RADIO_OFF = 0, WIFI_STATUS_RADIO_ON = 1 } wifi_status_t;
typedef enum { WIFI_KEY_MANAGEMENT_NONE, WIFI_KEY_MANAGEMENT_WEP, WIFI_KEY_MANAGEMENT_WPA } wifi_key_management_t;
typedef enum { WIFI_SECURITY_TYPE_OPEN, WIFI_SECURITY_TYPE_WEP, WIFI_SECURITY_TYPE_PSK, WIFI_SECURITY_TYPE_EAP } wifi_security_type_t;
typedef enum { WIFI_STATION_CONNECTED, WIFI_STATION_DISCONNECTED } wifi_station_connection_state_t;
typedef enum { WIFI_SCAN_REPORT_CONNECTION, WIFI_SCAN_REPORT_UNKNOWN } wifi_scan_report_t;
enum { WIFI_NETWORK_FLAGS_WPA2_ENTERPRISE = 1, WIFI_NETWORK_FLAGS_WPA_ENTERPRISE = 2, WIFI_NETWORK_FLAGS_WPA2_PERSONAL = 4, WIFI_NETWORK_FLAGS_WPA_PERSONAL = 8, WIFI_NETWORK_FLAGS_ESS = 16, WIFI_NETWORK_FLAGS_P2P = 32 };
typedef struct wifi_scan_results_t wifi_scan_results_t;
typedef struct wifi_user_profile_list_t wifi_user_profile_list_t;
wifi_result_t wifi_get_status(wifi_status_t *st);
wifi_result_t wifi_get_scan_results(wifi_scan_results_t **res, wifi_scan_report_t *report, int *n);
wifi_result_t wifi_free_scan_results(wifi_scan_results_t *res);
wifi_result_t wifi_get_scan_result_ssid(wifi_scan_results_t *res, int i, char *ssid);
wifi_result_t wifi_get_scan_result_bssid(wifi_scan_results_t *res, int i, uint8_t *b);
wifi_result_t wifi_get_scan_result_freq(wifi_scan_results_t *res, int i, int *freq);
wifi_result_t wifi_get_scan_result_signal_level(wifi_scan_results_t *res, int i, int *level);
wifi_result_t wifi_get_scan_result_flags(wifi_scan_results_t *res, int i, wifi_key_management_t *km, uint32_t *flags);
wifi_result_t wifi_station_connection_get_state(wifi_station_connection_state_t *st);
wifi_result_t wifi_station_connection_get_ssid(char *ssid);
wifi_result_t wifi_station_connection_get_bssid(uint8_t *b);
wifi_result_t wifi_station_connection_get_channel(int *ch);
wifi_result_t wifi_set_sta_power(bool on);
wifi_result_t wifi_get_user_profiles(wifi_user_profile_list_t **p, int *n);
wifi_result_t wifi_free_user_profiles(wifi_user_profile_list_t **p);
wifi_result_t wifi_get_user_profile_ssid(wifi_user_profile_list_t *p, int i, char *ssid);
wifi_result_t wifi_get_user_profile_security(wifi_user_profile_list_t *p, int i, wifi_security_type_t *sec);
#endif
