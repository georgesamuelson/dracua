/*
 * dracua host-embedding ABI: flat, versioned, pure C11 header.
 *
 * Shared conventions
 * - Every call uses caller-owned buffers: `(ptr, size_t)` for input/output byte slices and
 *   `uint64_t *out_len` for the exact UTF-8 byte length produced. No heap allocation crosses
 *   this ABI, so callers never need a free function and cannot leak memory.
 * - Text and JSON payloads are UTF-8 without a terminating NUL byte.
 * - Passing `(NULL, 0)` for `out_buf` is a size query: the call writes the required byte count
 *   into `*out_len`, leaves no buffer modified, and returns `DRACUA_ERR_BUFFER_TOO_SMALL`.
 * - Raise `DRACUA_ABI_VERSION` whenever a prototype, status code, or JSON payload shape changes.
 */
#ifndef DRACUA_ABI_H
#define DRACUA_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DRACUA_ABI_VERSION 1
#define DRACUA_PROTOCOL_VERSION 1

/* Status codes returned across the C ABI. */
#define DRACUA_OK 0
#define DRACUA_ERR_INVALID_ARG (-1)
#define DRACUA_ERR_BUFFER_TOO_SMALL (-2)
#define DRACUA_ERR_INVALID_JSON (-3)
#define DRACUA_ERR_CONTRACT_VIOLATION (-4)

/* Returns DRACUA_ABI_VERSION. */
int32_t dracua_abi_version(void);

/* Returns DRACUA_PROTOCOL_VERSION (mirrors x-dracua-protocol in contract/schema.json). */
int32_t dracua_protocol_version(void);

/*
 * Copies the UTF-8 contract version string (e.g. "0.2.0-draft") into caller-owned out_buf
 * and stores its byte length in *out_len. Pass (NULL, 0) for a size query.
 */
int32_t dracua_version_copy(uint8_t *out_buf_ptr, size_t out_buf_len, uint64_t *out_len);

/*
 * Maps a contract OutcomeStatus name ("confirmed", "refused", "partial", "unverifiable",
 * or "suspected_noop") to its CLI exit code (0, 2, 3, 4, or 5), or returns
 * DRACUA_ERR_INVALID_ARG on an unknown name.
 */
int32_t dracua_outcome_exit_code(const uint8_t *outcome_utf8_ptr, size_t outcome_utf8_len);

/*
 * Evaluates session policy for a JSON PolicyEvalInput object and writes a JSON
 * PolicyEvalOutput object into out_buf. Returns DRACUA_OK, DRACUA_ERR_BUFFER_TOO_SMALL,
 * or DRACUA_ERR_INVALID_JSON.
 */
int32_t dracua_evaluate_policy_json(const uint8_t *req_json_ptr, size_t req_json_len,
                                    uint8_t *out_buf_ptr, size_t out_buf_len,
                                    uint64_t *out_len);

/*
 * Redacts registered secrets and credential shapes from a JSON RedactInput object and writes
 * a JSON RedactOutput object into out_buf. Returns DRACUA_OK, DRACUA_ERR_BUFFER_TOO_SMALL,
 * or DRACUA_ERR_INVALID_JSON.
 */
int32_t dracua_redact_json(const uint8_t *req_json_ptr, size_t req_json_len,
                           uint8_t *out_buf_ptr, size_t out_buf_len, uint64_t *out_len);

/*
 * Validates a JSON ActionResponse object against contract/schema.json outcome rules and
 * writes a JSON ValidateResponseOutput object into out_buf. Returns DRACUA_OK when valid,
 * DRACUA_ERR_CONTRACT_VIOLATION when a contract rule is broken, DRACUA_ERR_BUFFER_TOO_SMALL
 * when out_buf cannot hold the result JSON, or DRACUA_ERR_INVALID_JSON on malformed JSON.
 */
int32_t dracua_validate_response_json(const uint8_t *resp_json_ptr, size_t resp_json_len,
                                      uint8_t *out_buf_ptr, size_t out_buf_len,
                                      uint64_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* DRACUA_ABI_H */
