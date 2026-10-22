# Payload to transmit. When the local module is ROOT, a destination is needed:
# either set has_destination/destination or configure the default_destination
# parameter. SLAVE modules ignore the destination (pre-configured peer).
bool has_destination
uint8[8] destination
uint8[] data
