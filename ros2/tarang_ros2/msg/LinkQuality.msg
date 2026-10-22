# RSSI/SNR of the last packet received by the local module (command 00 30).
builtin_interfaces/Time stamp
bool valid          # false until a packet has been received
int16 rssi_dbm
float32 snr_db
string raw          # exact text returned by the module, e.g. "-61,7"
