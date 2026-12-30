/*
 * Internal pure-C11 helper declarations shared by dracua_windows_core.c,
 * dracua_windows_win32.cpp, and shim_unit_test.c.
 */
#ifndef DRACUA_WINDOWS_INTERNAL_H
#define DRACUA_WINDOWS_INTERNAL_H

#include "dracua_windows_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Windows mandatory integrity RID constants (SECURITY_MANDATORY_*_RID). */
#define DRACUA_WIN_RID_UNTRUSTED 0x0000u
#define DRACUA_WIN_RID_LOW 0x1000u
#define DRACUA_WIN_RID_MEDIUM 0x2000u
#define DRACUA_WIN_RID_MEDIUM_PLUS 0x2100u
#define DRACUA_WIN_RID_HIGH 0x3000u
#define DRACUA_WIN_RID_SYSTEM 0x4000u

/* WTS_CONNECTSTATE_CLASS values relevant to desktop liveness checks. */
#define DRACUA_WIN_WTS_ACTIVE 0
#define DRACUA_WIN_WTS_CONNECTED 1
#define DRACUA_WIN_WTS_DISCONNECTED 4

/* UIA_EditControlTypeId. */
#define DRACUA_WIN_UIA_EDIT_CONTROL_TYPE 50004

/* Largest exact integer representable in IEEE-754 double (2^53 - 1). */
#define DRACUA_WIN_ELEMENT_ID_MASK 0x1FFFFFFFFFFFFFULL

/* #49 Per-Monitor V2 non-overlapping coordinate math. */
int32_t dracua_win_phys_to_local_dip(const dracua_windows_display_t *display, double phys_x,
                                     double phys_y, double *out_dip_x, double *out_dip_y);

int32_t dracua_win_local_dip_to_phys(const dracua_windows_display_t *display, double dip_x,
                                     double dip_y, double *out_phys_x, double *out_phys_y);

int32_t dracua_win_find_display_for_phys_point(const dracua_windows_display_t *displays,
                                               size_t count, double phys_x, double phys_y,
                                               size_t *out_index);

int32_t dracua_win_phys_to_virtual_desk_abs(double phys_x, double phys_y, double vdesk_x,
                                            double vdesk_y, double vdesk_w, double vdesk_h,
                                            int32_t *out_abs_x, int32_t *out_abs_y);

int32_t dracua_win_displays_are_disjoint(const dracua_windows_display_t *displays, size_t count);

/* UIPI integrity-level and session-isolation gates. */
int32_t dracua_win_check_uipi(uint32_t caller_rid, uint32_t target_rid, int32_t caller_uiaccess);

int32_t dracua_win_check_session_match(uint32_t caller_session_id, uint32_t target_session_id);

/* Secure desktop, WTS session, and display power gate. */
int32_t dracua_win_check_desktop_state(int32_t input_desktop_open_ok, const char *desktop_name,
                                       int32_t wts_connect_state, int32_t session_locked,
                                       int32_t display_asleep);

/* PostMessageW surface-class allowlist and int16 client coordinate bounds check. */
int32_t dracua_win_bg_surface_allowed(uint32_t surface_kind, int32_t has_client_point,
                                      double client_x, double client_y);

/* In-C UIA password and sensitive-field redaction gate. */
int32_t dracua_win_should_redact_uia_element(int32_t is_password, int32_t control_type_id,
                                             const char *name_utf8,
                                             const char *automation_id_utf8);

/* 53-bit stable element identifier hash from UIA RuntimeId bytes. */
uint64_t dracua_win_hash_runtime_id(uint64_t epoch, const int32_t *runtime_id,
                                    size_t runtime_id_len, uint32_t twin_ordinal);

/* Shared caller-owned UTF-8 buffer protocol helper. */
int32_t dracua_win_copy_utf8_buf(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap,
                                 uint64_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* DRACUA_WINDOWS_INTERNAL_H */
