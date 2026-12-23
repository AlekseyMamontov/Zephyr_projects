/* canopen_sdo.h - small CANopen SDO server (CiA 301), expedited transfers only (1..4 bytes).
 *
 * The application gives a table of objects (its object dictionary); the server answers the requests
 * 0x600 + node with replies 0x580 + node. Segmented and block transfers are answered with an abort.
 * Every request and its reply is printed to the terminal (from the interface thread, see sdo_server_log_print).
 * When to answer (setup mode, while the machine works) is decided by the application. */
#ifndef CANOPEN_SDO_H_
#define CANOPEN_SDO_H_

#include <stdint.h>

/* SDO abort codes (CiA 301, 7.2.4.3.17) */
#define SDO_ABORT_NONE                 0x00000000u
#define SDO_ABORT_COMMAND_INVALID      0x05040001u   // client command specifier not valid (also: segmented transfer)
#define SDO_ABORT_READ_WRITE_ONLY      0x06010001u   // attempt to read a write only object
#define SDO_ABORT_WRITE_READ_ONLY      0x06010002u   // attempt to write a read only object
#define SDO_ABORT_OBJECT_MISSING       0x06020000u   // object does not exist in the object dictionary
#define SDO_ABORT_LENGTH_MISMATCH      0x06070010u   // data type does not match, length of service parameter does not match
#define SDO_ABORT_SUBINDEX_MISSING     0x06090011u   // sub-index does not exist
#define SDO_ABORT_VALUE_INVALID        0x06090030u   // invalid value for parameter
#define SDO_ABORT_VALUE_TOO_HIGH       0x06090031u
#define SDO_ABORT_VALUE_TOO_LOW        0x06090032u
#define SDO_ABORT_GENERAL              0x08000000u
#define SDO_ABORT_STORE_FAILED         0x08000020u   // data cannot be transferred or stored (also: wrong "save"/"load" signature)
#define SDO_ABORT_DEVICE_STATE         0x08000022u   // ... because of the present device state (a command is still running)

#define SDO_REPLY_DEFERRED             0xFFFFFFFFu   // write handler: the reply is sent later by sdo_server_reply_deferred()

enum sdo_object_access{
	SDO_ACCESS_READ_ONLY  = 1,
	SDO_ACCESS_WRITE_ONLY = 2,
	SDO_ACCESS_READ_WRITE = 3,
};

struct sdo_object;
typedef uint32_t (*sdo_read_handler)(const struct sdo_object* object, uint32_t* value);   // returns an abort code
typedef uint32_t (*sdo_write_handler)(const struct sdo_object* object, int32_t value);    // returns an abort code
typedef void     (*sdo_written_handler)(const struct sdo_object* object);

/* One sub-index of the object dictionary.
 *  - variable != NULL: the value lives in an int32_t in RAM; a write is checked against minimum..maximum
 *    (minimum < 0 means a signed object: the received bytes are sign-extended), then written() is called;
 *  - variable == NULL and no handlers: a constant, its value is `minimum`;
 *  - read / write handlers replace the variable (values kept in other types, commands). */
struct sdo_object{
	uint16_t            index;
	uint8_t             subindex;
	uint8_t             size;          // 1, 2, 3 or 4 bytes
	uint8_t             access;        // enum sdo_object_access
	int32_t*            variable;
	int32_t             minimum;
	int32_t             maximum;
	sdo_read_handler    read;
	sdo_write_handler   write;
	sdo_written_handler written;
};

/* dictionary: table sorted in any order; request_identifier 0x600 + node, reply_identifier 0x580 + node */
void sdo_server_init(const struct sdo_object* dictionary, uint16_t object_count,
		     uint16_t request_identifier, uint16_t reply_identifier);

/* A received frame with the request identifier: answer it (process thread). Returns 1 if the frame was an SDO request.
 * read_only = 1: reads are answered, every write gets the abort SDO_ABORT_DEVICE_STATE (machine at work). */
uint8_t sdo_server_process(uint16_t identifier, const uint8_t* data, uint8_t length, uint8_t read_only);

/* A request that is not answered (SDO switched off in the present state): only logged */
void sdo_server_ignore(uint16_t identifier, const uint8_t* data, uint8_t length);

/* Finish a write that returned SDO_REPLY_DEFERRED (abort code, SDO_ABORT_NONE = success) */
void sdo_server_reply_deferred(uint32_t abort_code);

/* Print the logged requests and replies (interface thread, lowest priority) */
void sdo_server_log_print(void);

#endif /* CANOPEN_SDO_H_ */
