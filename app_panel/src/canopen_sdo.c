/* canopen_sdo.c - small CANopen SDO server (CiA 301), expedited transfers only. See canopen_sdo.h.
 *
 * Request (client -> server, 0x600 + node), byte 0 = command specifier:
 *   0x40                upload (read) request
 *   0x23/0x27/0x2B/0x2F expedited download (write) of 4/3/2/1 bytes, 0x22 - expedited without size (4 bytes taken)
 *   0x80                abort from the client (ignored)
 * Reply (server -> client, 0x580 + node):
 *   0x43/0x47/0x4B/0x4F read reply with 4/3/2/1 bytes, 0x60 write confirmed, 0x80 abort + code in bytes 4..7.
 * Bytes 1..2 - index (little endian), byte 3 - sub-index in every request and reply. */
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <string.h>

#include "canopen_sdo.h"

extern const struct device *const can_dev;        // src/main.c

static const struct sdo_object* sdo_dictionary;
static uint16_t sdo_object_count;
static uint16_t sdo_request_identifier, sdo_reply_identifier;

static uint8_t  sdo_deferred_pending;              // a write handler returned SDO_REPLY_DEFERRED
static uint8_t  sdo_deferred_request[8];

/* ---- Log of requests and replies (filled by the process thread, printed by the interface thread) ---- */
#define SDO_LOG_ENTRIES 8                          // power of two
struct sdo_log_entry{
	uint8_t request[8];
	uint8_t reply[8];
};
static struct sdo_log_entry sdo_log[SDO_LOG_ENTRIES];
static uint32_t sdo_log_written, sdo_log_printed;
static struct k_spinlock sdo_log_lock;

static void sdo_log_add(const uint8_t* request, const uint8_t* reply){

	k_spinlock_key_t key = k_spin_lock(&sdo_log_lock);
	struct sdo_log_entry* entry = &sdo_log[sdo_log_written & (SDO_LOG_ENTRIES - 1)];

	memcpy(entry->request, request, 8);
	memcpy(entry->reply, reply, 8);
	sdo_log_written++;
	if(sdo_log_written - sdo_log_printed > SDO_LOG_ENTRIES) sdo_log_printed = sdo_log_written - SDO_LOG_ENTRIES;  // oldest lost
	k_spin_unlock(&sdo_log_lock, key);
}

static uint32_t sdo_bytes_value(const uint8_t* bytes){
	return bytes[0] | (bytes[1] << 8) | (bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

/* Two lines per transfer, 40 columns:
 *   SDO  rx 2B 00 20 01 D2 00 00 00
 *   SDO  tx 2000:01 written
 *   SDO  tx 2000:01 = 210 (0xD2)          - read reply
 *   SDO  tx 2050:00 abort 06020000        - abort */
void sdo_server_log_print(void){

	struct sdo_log_entry entry;

	while(1){
		k_spinlock_key_t key = k_spin_lock(&sdo_log_lock);
		if(sdo_log_printed == sdo_log_written){ k_spin_unlock(&sdo_log_lock, key); return; }
		entry = sdo_log[sdo_log_printed & (SDO_LOG_ENTRIES - 1)];
		sdo_log_printed++;
		k_spin_unlock(&sdo_log_lock, key);

		const uint8_t* request = entry.request;
		const uint8_t* reply = entry.reply;
		uint16_t index = reply[1] | (reply[2] << 8);
		uint32_t value = sdo_bytes_value(&reply[4]);

		printk("SDO  rx %02X %02X %02X %02X %02X %02X %02X %02X\n", request[0], request[1], request[2], request[3],
		       request[4], request[5], request[6], request[7]);
		if(reply[0] == 0x00){                       // not answered: SDO switched off in the present state
			printk("SDO  -- no reply (SDO off at work)\n");
		}else if(reply[0] == 0x80){
			printk("SDO  tx %04X:%02X abort %08X\n", index, reply[3], value);
		}else if(reply[0] == 0x60){
			printk("SDO  tx %04X:%02X written\n", index, reply[3]);
		}else{
			uint8_t size = 4 - ((reply[0] >> 2) & 3);
			int32_t number = (int32_t)value;
			if(size < 4){
				value &= (1u << (size * 8)) - 1;
				number = (int32_t)value;
				if(size <= 2 && (value & (1u << (size * 8 - 1)))) number -= (int32_t)(1u << (size * 8));  // -10, not 65526
			}
			printk("SDO  tx %04X:%02X = %d (0x%X)\n", index, reply[3], number, value);
		}
	}
}

/* ---- Server ---- */
static void sdo_tx_done(const struct device* device, int error, void* argument){ }

static void sdo_reply_send(const uint8_t* request, const uint8_t* reply){

	struct can_frame frame = { .id = sdo_reply_identifier, .dlc = 8 };

	memcpy(frame.data, reply, 8);
	can_send(can_dev, &frame, K_MSEC(5), sdo_tx_done, NULL);   // waits only for a free mailbox, not for the acknowledge
	sdo_log_add(request, reply);
}

static void sdo_abort_send(const uint8_t* request, uint32_t abort_code){

	uint8_t reply[8] = { 0x80, request[1], request[2], request[3],
			     (uint8_t)abort_code, (uint8_t)(abort_code >> 8), (uint8_t)(abort_code >> 16), (uint8_t)(abort_code >> 24) };
	sdo_reply_send(request, reply);
}

static void sdo_write_confirm_send(const uint8_t* request){

	uint8_t reply[8] = { 0x60, request[1], request[2], request[3], 0, 0, 0, 0 };
	sdo_reply_send(request, reply);
}

/* The object, or NULL with the abort code (object or only its sub-index missing) */
static const struct sdo_object* sdo_object_find(uint16_t index, uint8_t subindex, uint32_t* abort_code){

	uint8_t index_found = 0;

	for(uint16_t number = 0; number < sdo_object_count; number++){
		const struct sdo_object* object = &sdo_dictionary[number];
		if(object->index != index) continue;
		if(object->subindex == subindex) return object;
		index_found = 1;
	}
	*abort_code = index_found ? SDO_ABORT_SUBINDEX_MISSING : SDO_ABORT_OBJECT_MISSING;
	return NULL;
}

static void sdo_upload(const uint8_t* request, const struct sdo_object* object){

	uint32_t value = 0;
	uint32_t abort_code = SDO_ABORT_NONE;

	if(!(object->access & SDO_ACCESS_READ_ONLY)){ sdo_abort_send(request, SDO_ABORT_READ_WRITE_ONLY); return; }

	if(object->read)          abort_code = object->read(object, &value);
	else if(object->variable) value = (uint32_t)*(object->variable);
	else                      value = (uint32_t)object->minimum;          // constant
	if(abort_code != SDO_ABORT_NONE){ sdo_abort_send(request, abort_code); return; }

	uint8_t reply[8] = { (uint8_t)(0x43 | ((4 - object->size) << 2)), request[1], request[2], request[3],
			     (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
	for(uint8_t position = 4 + object->size; position < 8; position++) reply[position] = 0;
	sdo_reply_send(request, reply);
}

static void sdo_download(const uint8_t* request, const struct sdo_object* object){

	uint8_t command = request[0];
	uint8_t size = (command & 0x01) ? 4 - ((command >> 2) & 3) : 4;     // s = 0: size not indicated
	uint32_t raw = request[4] | (request[5] << 8) | (request[6] << 16) | ((uint32_t)request[7] << 24);
	int32_t value;
	uint32_t abort_code;

	if(!(command & 0x02)){ sdo_abort_send(request, SDO_ABORT_COMMAND_INVALID); return; }      // segmented: not supported
	if(!(object->access & SDO_ACCESS_WRITE_ONLY)){ sdo_abort_send(request, SDO_ABORT_WRITE_READ_ONLY); return; }
	if((command & 0x01) && size != object->size){ sdo_abort_send(request, SDO_ABORT_LENGTH_MISMATCH); return; }

	size = object->size;
	if(size < 4) raw &= (1u << (size * 8)) - 1;
	value = (int32_t)raw;
	if(object->minimum < 0 && size < 4 && (raw & (1u << (size * 8 - 1)))){
		value = (int32_t)(raw | ~((1u << (size * 8)) - 1));             // signed object: sign extension
	}

	if(object->write){
		abort_code = object->write(object, value);
		if(abort_code == SDO_REPLY_DEFERRED){                             // the application answers later
			memcpy(sdo_deferred_request, request, 8);
			sdo_deferred_pending = 1;
			return;
		}
		if(abort_code != SDO_ABORT_NONE){ sdo_abort_send(request, abort_code); return; }
		sdo_write_confirm_send(request);
		return;
	}
	if(!object->variable){ sdo_abort_send(request, SDO_ABORT_WRITE_READ_ONLY); return; }
	if(value > object->maximum){ sdo_abort_send(request, SDO_ABORT_VALUE_TOO_HIGH); return; }
	if(value < object->minimum){ sdo_abort_send(request, SDO_ABORT_VALUE_TOO_LOW); return; }

	*(object->variable) = value;
	if(object->written) object->written(object);
	sdo_write_confirm_send(request);
}

void sdo_server_init(const struct sdo_object* dictionary, uint16_t object_count,
		     uint16_t request_identifier, uint16_t reply_identifier){

	sdo_dictionary = dictionary;
	sdo_object_count = object_count;
	sdo_request_identifier = request_identifier;
	sdo_reply_identifier = reply_identifier;
}

uint8_t sdo_server_process(uint16_t identifier, const uint8_t* data, uint8_t length, uint8_t read_only){

	uint8_t request[8] = {0};
	uint32_t abort_code = SDO_ABORT_NONE;

	if(identifier != sdo_request_identifier || !sdo_dictionary) return 0;
	if(length != 8) return 1;                       // CiA 301: SDO frames always have 8 data bytes
	memcpy(request, data, 8);

	uint8_t command = request[0] & 0xE0;           // ccs: bits 7..5
	if(command == 0x80) return 1;                   // abort from the client: nothing to answer

	if(command != 0x40 && command != 0x20){ sdo_abort_send(request, SDO_ABORT_COMMAND_INVALID); return 1; }
	if(sdo_deferred_pending){ sdo_abort_send(request, SDO_ABORT_DEVICE_STATE); return 1; }

	const struct sdo_object* object = sdo_object_find(request[1] | (request[2] << 8), request[3], &abort_code);
	if(!object){ sdo_abort_send(request, abort_code); return 1; }

	if(command == 0x40)  sdo_upload(request, object);
	else if(read_only)   sdo_abort_send(request, SDO_ABORT_DEVICE_STATE);      // no writes while the machine works
	else                 sdo_download(request, object);
	return 1;
}

void sdo_server_ignore(uint16_t identifier, const uint8_t* data, uint8_t length){

	uint8_t request[8] = {0};
	static const uint8_t no_reply[8] = {0};       // command 0x00: marks "not answered" in the log

	if(identifier != sdo_request_identifier || length != 8) return;
	memcpy(request, data, 8);
	sdo_log_add(request, no_reply);
}

void sdo_server_reply_deferred(uint32_t abort_code){

	if(!sdo_deferred_pending) return;
	if(abort_code == SDO_ABORT_NONE) sdo_write_confirm_send(sdo_deferred_request);
	else                             sdo_abort_send(sdo_deferred_request, abort_code);
	sdo_deferred_pending = 0;
}
