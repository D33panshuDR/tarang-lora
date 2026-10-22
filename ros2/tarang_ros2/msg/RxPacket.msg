# Application data received over the air by the local Tarang module.
builtin_interfaces/Time stamp
# Sender address. Only ROOT receivers get it (firmware v0_0_9); has_source is
# false when the local module is a SLAVE.
bool has_source
uint8[8] source
bool multicast
uint8[] data
