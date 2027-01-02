/* The BlackBerry Hub's library as app/bb10-push/hub.c asks it, for tools/test-hub.c. */
#ifndef PC_UNIFIED_DATA_SOURCE_H
#define PC_UNIFIED_DATA_SOURCE_H
#include <stdbool.h>
typedef void *uds_context_t;
typedef struct uds_account_data { long long id; char name[200], icon[260], target[260]; int type; } uds_account_data_t;
typedef struct uds_inbox_item_data { long long account, time; char source[60], name[400], words[8000], icon[260], mime[60], data[100]; int unread; bool notify; } uds_inbox_item_data_t;
enum { UDS_SUCCESS = 0, UDS_ERROR_FAILED = 501, UDS_ERROR_DISCONNECTED = 502, UDS_ERROR_TIMEOUT = 505 };
enum { UDS_REGISTRATION_NEW = 1, UDS_REGISTRATION_EXISTS = 2 };
typedef enum { UDS_ACCOUNT_TYPE_IM = 6 } uds_account_type_t;
int uds_init(uds_context_t *h, bool async);
int uds_close(uds_context_t *h);
int uds_register_client(uds_context_t h, const char *service, const char *lib, const char *assets);
int uds_unregister_client(uds_context_t h);
int uds_get_service_status(uds_context_t h);
uds_account_data_t *uds_account_data_create();
void uds_account_data_destroy(uds_account_data_t *a);
void uds_account_data_set_id(uds_account_data_t *a, long long id);
void uds_account_data_set_name(uds_account_data_t *a, const char *s);
void uds_account_data_set_description(uds_account_data_t *a, const char *s);
void uds_account_data_set_icon(uds_account_data_t *a, const char *s);
void uds_account_data_set_locked_icon(uds_account_data_t *a, const char *s);
void uds_account_data_set_compose_icon(uds_account_data_t *a, const char *s);
void uds_account_data_set_supports_compose(uds_account_data_t *a, bool b);
void uds_account_data_set_target_name(uds_account_data_t *a, const char *s);
void uds_account_data_set_type(uds_account_data_t *a, uds_account_type_t t);
int uds_account_added(uds_context_t h, uds_account_data_t *a);
int uds_account_updated(uds_context_t h, uds_account_data_t *a);
int uds_account_removed(uds_context_t h, long long id);
uds_inbox_item_data_t *uds_inbox_item_data_create();
void uds_inbox_item_data_destroy(uds_inbox_item_data_t *d);
void uds_inbox_item_data_set_account_id(uds_inbox_item_data_t *d, long long id);
void uds_inbox_item_data_set_source_id(uds_inbox_item_data_t *d, char *s);
void uds_inbox_item_data_set_sync_id(uds_inbox_item_data_t *d, char *s);
void uds_inbox_item_data_set_name(uds_inbox_item_data_t *d, const char *s);
void uds_inbox_item_data_set_description(uds_inbox_item_data_t *d, const char *s);
void uds_inbox_item_data_set_icon(uds_inbox_item_data_t *d, const char *s);
void uds_inbox_item_data_set_mime_type(uds_inbox_item_data_t *d, const char *s);
void uds_inbox_item_data_set_user_data(uds_inbox_item_data_t *d, const char *s);
void uds_inbox_item_data_set_timestamp(uds_inbox_item_data_t *d, long long t);
void uds_inbox_item_data_set_unread_count(uds_inbox_item_data_t *d, int n);
void uds_inbox_item_data_set_total_count(uds_inbox_item_data_t *d, int n);
void uds_inbox_item_data_set_context_state(uds_inbox_item_data_t *d, unsigned n);
void uds_inbox_item_data_set_notification_state(uds_inbox_item_data_t *d, bool b);
int uds_item_added(uds_context_t h, const uds_inbox_item_data_t *d);
int uds_item_updated(uds_context_t h, const uds_inbox_item_data_t *d);
#endif
