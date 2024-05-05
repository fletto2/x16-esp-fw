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
```
idf.py build
```
