### Create main/include/wifi\_pw.h containing  
```
#define CONFIG_WIFI_SSID "XXXXXXXX"
#define CONFIG_WIFI_PASS "XXXXXXXX"
```

### Build with  
```shell
idf.py build -DFW_CALYPSO
```

### Read VERA firmware  
```shell
curl -o vera.bin http://calypso.local:8080/firmware
```

### Write VERA firmware  
```shell
curl -X POST -d @vera.bin http://calypso.local:8080/firmware
```
