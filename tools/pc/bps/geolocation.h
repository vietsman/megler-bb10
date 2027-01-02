/* BPS's location as app/bb10/location.c asks it, for tools/test-location.c. */
#ifndef PC_GEOLOCATION_H
#define PC_GEOLOCATION_H
#include <stdbool.h>
#include <bps/bps.h>
#ifndef BPS_SUCCESS
#define BPS_SUCCESS 0
#endif
int bps_event_get_domain(bps_event_t *ev);
unsigned bps_event_get_code(bps_event_t *ev);
enum { GEOLOCATION_INFO = 1, GEOLOCATION_CANCEL = 2, GEOLOCATION_ERROR = 3, GEOLOCATION_STATUS = 4 };
typedef enum { GEOLOCATION_PROVIDER_UNRECOGNIZED = 0, GEOLOCATION_PROVIDER_HYBRID = 1, GEOLOCATION_PROVIDER_GNSS = 2, GEOLOCATION_PROVIDER_NETWORK = 3 } geolocation_provider_t;
typedef enum { GEOLOCATION_FIX_TYPE_BEST = 1 } geolocation_fix_type_t;
typedef enum {
    GEOLOCATION_ERROR_FATAL_DISABLED = 1, GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION = 2, GEOLOCATION_ERROR_FATAL_INSUFFICIENT_PROVIDERS = 3,
    GEOLOCATION_ERROR_FATAL_INVALID_REQUEST = 4, GEOLOCATION_ERROR_FATAL_PERMISSION = 6, GEOLOCATION_ERROR_WARN_TIMEOUT = 0x10000,
    GEOLOCATION_ERROR_WARN_LOST_TRACKING = 0x10001, GEOLOCATION_ERROR_WARN_STATIONARY = 0x10002
} geolocation_error_t;
int geolocation_get_domain(void);
void geolocation_set_period(unsigned period);
void geolocation_set_accuracy(unsigned accuracy);
void geolocation_set_response_time(unsigned response_time);
void geolocation_set_background(bool background);
void geolocation_set_last_known(bool last_known);
int geolocation_set_provider(geolocation_provider_t provider);
int geolocation_set_fix_type(geolocation_fix_type_t fix_type);
void geolocation_set_report_satellite_info(bool report);
int geolocation_request_events(int flags);
int geolocation_stop_events(int flags);
geolocation_provider_t geolocation_event_get_provider(bps_event_t *ev);
bool geolocation_event_is_provider_valid(bps_event_t *ev);
double geolocation_event_get_latitude(bps_event_t *ev);
bool geolocation_event_is_latitude_valid(bps_event_t *ev);
double geolocation_event_get_longitude(bps_event_t *ev);
bool geolocation_event_is_longitude_valid(bps_event_t *ev);
double geolocation_event_get_accuracy(bps_event_t *ev);
bool geolocation_event_is_accuracy_valid(bps_event_t *ev);
bool geolocation_event_is_coarse(bps_event_t *ev);
double geolocation_event_get_altitude(bps_event_t *ev);
bool geolocation_event_is_altitude_valid(bps_event_t *ev);
double geolocation_event_get_altitude_accuracy(bps_event_t *ev);
bool geolocation_event_is_altitude_accuracy_valid(bps_event_t *ev);
double geolocation_event_get_heading(bps_event_t *ev);
bool geolocation_event_is_heading_valid(bps_event_t *ev);
double geolocation_event_get_speed(bps_event_t *ev);
bool geolocation_event_is_speed_valid(bps_event_t *ev);
long long geolocation_event_get_utc_time(bps_event_t *ev);
bool geolocation_event_is_utc_time_valid(bps_event_t *ev);
int geolocation_event_get_num_satellites_total(bps_event_t *ev);
bool geolocation_event_is_num_satellites_valid(bps_event_t *ev);
double geolocation_event_get_satellite_carrier_to_noise_ratio(bps_event_t *ev, int index);
int geolocation_event_get_error_code(bps_event_t *ev);
#endif
