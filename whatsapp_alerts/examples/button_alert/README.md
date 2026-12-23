# Button alert

Sends a WhatsApp message when the BOOT button is pressed. Put a door contact between a pin and
ground, and it is a door alarm.

1. Make the template `sensor_alert` in English and wait until WhatsApp approves it, usually
   within a day:

   ```
   Alert from {{1}}: it is now {{2}}. Please have a look.
   ```

2. Run `idf.py menuconfig`. Set the network under **Example Connection Configuration**, and the
   keys and your phone number under **WhatsApp alert**.
3. Run `idf.py flash monitor` and press the button.

```
I (3412) button_alert: ready, press the button
I (9871) button_alert: sent, id wamid.HBgM...
```

Press it again at once and nothing is sent: the same alert waits 60 seconds.

The keys are stored in the flash of the chip, where somebody who holds the board can read them.
For a device that leaves your house turn on
[flash encryption](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/security/flash-encryption.html).
