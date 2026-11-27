# Походження основи

Core, HAL/CMSIS, startup та базова конфігурація походять із дозволеного SP-Boilerplate та [wokwi/stm32-hello-wokwi](https://github.com/wokwi/stm32-hello-wokwi). Ліцензії залежностей збережені в репозиторії. [Vendor manifest](vendor-manifest.json) фіксує точні хеші Drivers.

Порт плати (`firmware/Platform/board.c`) та драйвер MPU6050 (`firmware/Devices/mpu6050.c`) продовжують спільний код попередніх ревізій LightBench, SpinWatch і LabWatch. У LightBench до адаптера додано кнопку та маркери точки й IMU, а в драйвері встановлено частоту вибірки 50 Гц. Історичні версії для порівняння: [LightBench](https://github.com/Th1sMaxOn/LightBench/tree/497cae7d000bce2db540bdd58250391d8dfd8837/firmware), [SpinWatch](https://github.com/FA1RY2412/SpinWatch/tree/8361b0fd029deb187191f1003d6ad04d2d4eac06/firmware), [LabWatch](https://github.com/StasDobranovskyi/LabWatch/tree/9d174589d4ecbdcb13a68672b962576d9758063f/firmware).

Прикладні модулі LightBench `bench`, `pose`, `records`, `protocol` та перевірки серії описують часові пари освітленості й положення, точки оператора та CSV-знімок. [Записи LightBench](captures/README.md) отримано під час окремого запуску цієї прошивки.
