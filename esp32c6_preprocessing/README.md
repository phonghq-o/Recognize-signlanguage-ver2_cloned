# ESP32-C6 Flex Sensor Reader

This project reads raw ADC values from five flex sensors connected to ADC1 channels 1 to 5 and prints them on a single line separated by tabs.
It also supports a passive UART request/response mode for external devices to query the latest ADC values.

## Hardware

- ESP32-C6 development board
- 5x flex sensors (or variable resistors)
- USB cable for power and programming

Connect each flex sensor to the ADC1 channels configured in the firmware (ADC_CHANNEL_1 through ADC_CHANNEL_5). Make sure the sensor voltage stays within the ADC input range.

## Build and Flash

```
idf.py -p PORT flash monitor
```

To exit the serial monitor, type `Ctrl-]`.

## Output Format

Each line contains the raw values for channels 1 to 5, separated by tabs:

```
I (1234) ADC_APP: ADC1	2401	2433	2288	1825	2848
```

## UART Passive Response

The device listens on UART0 at 115200 baud and only responds when it receives a request frame.

### Request Frame

- Start: 0xAA 0x55
- Command: 0x01 (read 5 ADC values)
- End: 0x55 0xAA

Hex example:

```
AA 55 01 55 AA
```

### Response Frame

- Start: 0x00 0x00
- Payload: 10 bytes (5x uint16 little-endian ADC values)
- CRC16-CCITT: 2 bytes (little-endian, poly 0x1021, init 0xFFFF)
- End: 0xFF 0xFF