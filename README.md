## Building
#### Install esp-clang
```shell
idf_tools.py install esp-clang
```

#### Create main/include/wifi\_pw.h containing  
```c
#define CONFIG_WIFI_SSID "XXXXXXXX"
#define CONFIG_WIFI_PASS "XXXXXXXX"
```

#### Build with  
```shell
idf.py build -DFW_DIY=1
```
or
```shell
idf.py build -DFW_CALYPSO=1
```
---
## Usage
### Read VERA firmware  
```shell
curl -o vera.bin http://veraesp.local:8080/firmware
```
or
```shell
curl -o vera.bin http://calypso.local:8080/firmware
```

### Write VERA firmware  
```shell
curl -X POST -d @vera.bin http://veraesp.local:8080/firmware
```
or
```shell
curl -X POST -d @vera.bin http://calypso.local:8080/firmware
```