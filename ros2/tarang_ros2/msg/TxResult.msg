# Outcome of one transmission (see tarang::SendResult).
uint8 ACK=0      # delivered (Confirm on) / transmitted (Confirm off)
uint8 NACK=1     # failure status reported by the module
uint8 TIMEOUT=2  # no status: with Confirm on, the receiver did not acknowledge
uint8 SENT=3     # written without waiting (confirmed broadcast)
builtin_interfaces/Time stamp
uint8 outcome
int16 status_code     # raw 0x81 status byte, -1 if none arrived
uint32 latency_ms
uint32 payload_size
