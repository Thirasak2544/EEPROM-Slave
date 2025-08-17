#include <SPI.h>
#include <RadioLib.h>
#include <Arduino.h>
#include <Wire.h>
#include <PCF8575.h>
#include <EEPROM.h>

/**************************************/
/*            GPIO define             */
/**************************************/
#define RL_NI1  27
#define RL_NI2  32
#define RL_NI3  33

#define SW_Auto 26
#define SW_Man 25
#define SW_INOUT 12
#define SW_RELAY1 13
#define SW_TOGGLE 35

#define BUZZER 23

#define AC_LOAD 4               // Ouput load AC
#define zero_cross_detect 34     // Input detect

const int NSS_PIN = 5;
const int RST_PIN = 14;
const int DIO0_PIN = 15; // IRQ (Interrupt pin)

volatile bool loraPacketReceived = false;

const int LED_PIN = 2;



/**************************************/
/*       Constand define value        */
/**************************************/

// 10 seconds WDT

#define WDT_TIMEOUT 10

#define DEBOUNCE_TIME_MS 200 // เวลา debounce สำหรับปุ่มกด

#define DEBOUNCE_TIME_US 5000 // 5us สำหรับ Zero-Crossing (ป้องกันสัญญาณรบกวน)

// EEPROM Configuration
#define EEPROM_SIZE 512

// EEPROM Address Definitions
#define EEPROM_MODE_ADDR        0x00  // โหมดการทำงาน (0=OFF, 1=Manual, 2=Auto)
#define EEPROM_RELAY1_ADDR      0x04  // สถานะ Relay 1
#define EEPROM_RELAY2_ADDR      0x08  // สถานะ Relay 2  
#define EEPROM_RELAY3_ADDR      0x0C  // สถานะ Relay 3
#define EEPROM_TOGGLE_ADDR      0x10  // สถานะ Toggle
#define EEPROM_INOUT_ADDR       0x14  // สถานะ IN/OUT
#define EEPROM_DIMMER_ADDR      0x18  // ค่า Dimmer percentage
#define EEPROM_LAST_COMMAND_ADDR 0x1C  // คำสั่งล่าสุดจาก LoRa

/**************************************/
/*        define global variable      */
/**************************************/

String Percentage_input;

int percentage;

float time_delay_us = 0;

// void start();

void _off();

void _bz();

float PERCENT_to_TIME(int value);



Module module(NSS_PIN, DIO0_PIN, RST_PIN);

SX1278 lora(&module);



PCF8575 pcf8575(0x20);



// สร้าง TaskHandle สำหรับ Dimmer Task และใช้เป็น Notification Handle

TaskHandle_t DimmerTask;



// เพิ่มตัวแปร static เพื่อใช้สำหรับ debounce ของปุ่มกด

static unsigned long lastZeroCross = 0;

static unsigned long lastRelay1Press = 0;

static unsigned long lastTogglePress = 0;

static unsigned long lastInoutPress = 0;



/*****************************************/

/*  Interrupt Service Routine (ISR)      */

/*****************************************/

void IRAM_ATTR setLoRaFlag() {

  loraPacketReceived = true;

  Serial.println("[ISR] LoRa packet interrupt!");

}



// ISR สำหรับ Zero-Crossing จะทำหน้าที่แค่ส่งสัญญาณไปปลุก Dimmer Task

void IRAM_ATTR zero_crosss_int() {

  unsigned long now = micros();

  if (now - lastZeroCross > DEBOUNCE_TIME_US) {

    lastZeroCross = now;

    if (DimmerTask != NULL) {

      BaseType_t xHigherPriorityTaskWoken = pdFALSE;

      vTaskNotifyGiveFromISR(DimmerTask, &xHigherPriorityTaskWoken);

      if (xHigherPriorityTaskWoken == pdTRUE) {

        portYIELD_FROM_ISR();

      }

    }

  }

}



// ฟังก์ชันสำหรับเล่น Beep สั้นๆ

// void playBeep(int duration, int count) {

//   int beepFrequency;

//   if (count == 1) {

//     beepFrequency = 2048;

//   } else {

//     beepFrequency = 2048;

//   }



//   for (int i = 0; i < count; i++) {

//     tone(BUZZER, beepFrequency);

//     delay(duration);

//     noTone(BUZZER);

//     if (i < count - 1) {

//       delay(duration);

//     }

//   }

// }



/**************************************/

/*           define function          */

/**************************************/

// ฟังก์ชันสำหรับแปลงค่าเปอร์เซ็นต์เป็นเวลาหน่วงไมโครวินาที

float PERCENT_to_TIME(int value) {

  float _percent_value;

  // 1 Cycle มี 50Hz = 20mS คิดที่ Half cycle 100Hz = 10mS~ 0.01s

  _percent_value = 0.01 - ((float)value * 0.01 / 100);

  _percent_value = _percent_value * 1000000;

  // ถ้าค่าเป็น 0% ให้ส่งค่าที่ทำให้ไฟดับสนิท

  if (value == 0) return 9999;

  return _percent_value;

}



// ฟังก์ชันสำหรับปิด Relay และ LED ทั้งหมด

void _off() {

  digitalWrite(RL_NI1, LOW);

  digitalWrite(RL_NI2, LOW);

  digitalWrite(RL_NI3, LOW);

  pcf8575.write(0, HIGH);

  pcf8575.write(1, HIGH);

  pcf8575.write(2, HIGH);

  pcf8575.write(3, HIGH);

  pcf8575.write(4, HIGH);

  pcf8575.write(5, HIGH);

  pcf8575.write(6, HIGH);

  // ตั้งค่า Dimmer เป็น 0% เมื่อทุกอย่างถูกปิด

  time_delay_us = PERCENT_to_TIME(0);

}



// ฟังก์ชันสำหรับเล่นเสียง Beep สั้นๆ

// void _bz(){

//         digitalWrite(BUZZER,1);

//          delay(100);

//          digitalWrite(BUZZER,0);

//          delay(200);

//          digitalWrite(BUZZER,1);

//          delay(100);

//          digitalWrite(BUZZER,0);

//          delay(200);

// }



/**************************************/

/* FreeRTOS Task                      */

/**************************************/

// Dimmer Task จะถูกปลุกโดย ISR และทำหน้าที่หน่วงเวลาอย่างแม่นยำ

void DimmerFunction(void * parameter) {

  for (;;) {

    if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 1) {

      // ตรวจสอบว่าค่า time_delay_us ไม่ใช่ค่าสำหรับปิด

      if (time_delay_us < 9999) {

        delayMicroseconds((uint32_t)time_delay_us);

        digitalWrite(AC_LOAD, HIGH);

        // ระยะเวลาการเปิด Triac ควรสั้นที่สุด

        delayMicroseconds(200);

        digitalWrite(AC_LOAD, LOW);

      }

    }

  }

}



void beepPCF8575(int duration_ms) {

  pcf8575.write(0, LOW);    // เปิด buzzer

  // delay(duration_ms);       // รอ (block)

  pcf8575.write(0, HIGH);   // ปิด buzzer

}

// ฟังก์ชันสำหรับ EEPROM
void saveStateToEEPROM() {
    // บันทึกสถานะทั้งหมดลง EEPROM
    EEPROM.writeInt(EEPROM_MODE_ADDR, last_mode);
    EEPROM.writeInt(EEPROM_RELAY1_ADDR, relay1_state);
    EEPROM.writeInt(EEPROM_TOGGLE_ADDR, toggle_state);
    EEPROM.writeInt(EEPROM_INOUT_ADDR, _state);
    
    // คำนวณ percentage จาก time_delay_us (สำหรับ Dimmer)
    int dimmer_percent = 0;
    if (time_delay_us < 9999) {
        // แปลงกลับจาก time เป็น percentage
        float percent_float = (0.01 - (time_delay_us / 1000000.0)) * 100 / 0.01;
        dimmer_percent = (int)percent_float;
    }
    EEPROM.writeInt(EEPROM_DIMMER_ADDR, dimmer_percent);
    
    EEPROM.commit();
    Serial.println("State saved to EEPROM");
}

void loadStateFromEEPROM() {
    // อ่านสถานะจาก EEPROM
    int saved_mode = EEPROM.readInt(EEPROM_MODE_ADDR);
    int saved_relay1 = EEPROM.readInt(EEPROM_RELAY1_ADDR);
    int saved_toggle = EEPROM.readInt(EEPROM_TOGGLE_ADDR);
    int saved_inout = EEPROM.readInt(EEPROM_INOUT_ADDR);
    int saved_dimmer = EEPROM.readInt(EEPROM_DIMMER_ADDR);
    
    // ตรวจสอบค่าว่างเปล่าหรือผิดปกติ
    if (saved_mode == -1 || saved_mode == 0xFFFFFFFF) {
        // EEPROM ว่างเปล่า ตั้งค่าเริ่มต้น
        Serial.println("EEPROM empty, setting defaults");
        last_mode = 0;
        relay1_state = 0;
        toggle_state = 0;
        _state = 0;
        time_delay_us = PERCENT_to_TIME(0);
        return;
    }
    
    // กู้คืนสถานะ
    last_mode = saved_mode;
    relay1_state = saved_relay1;
    toggle_state = saved_toggle;
    _state = saved_inout;
    time_delay_us = PERCENT_to_TIME(saved_dimmer);
    
    // กู้คืนสถานะ Hardware
    restoreHardwareState();
    
    Serial.printf("State loaded from EEPROM - Mode: %d, Relay1: %d, Toggle: %d, InOut: %d, Dimmer: %d%%\n", 
                  last_mode, relay1_state, toggle_state, _state, saved_dimmer);
}

void restoreHardwareState() {
    // กู้คืนสถานะ Relay และ LED ตามค่าที่อ่านจาก EEPROM
    
    if (last_mode == 0) {
        // OFF Mode
        _off();
        return;
    }
    
    // กู้คืน Relay states
    if (relay1_state == 1) {
        digitalWrite(RL_NI1, HIGH);
        pcf8575.write(1, LOW);
        pcf8575.write(2, HIGH);
        pcf8575.write(3, LOW);
    } else {
        digitalWrite(RL_NI1, LOW);
        pcf8575.write(1, HIGH);
        pcf8575.write(2, LOW);
    }
    
    // กู้คืน Toggle states
    if (toggle_state == 1) {
        pcf8575.write(3, LOW);
        pcf8575.write(4, HIGH);
    } else if (toggle_state == 2) {
        pcf8575.write(3, HIGH);
        pcf8575.write(4, LOW);
    }
    
    // กู้คืน IN/OUT states
    if (_state == 1) { // FAN OUT
        digitalWrite(RL_NI2, HIGH);
        digitalWrite(RL_NI3, LOW);
        pcf8575.write(5, LOW);
        pcf8575.write(6, HIGH);
    } else if (_state == 2) { // FAN IN
        digitalWrite(RL_NI2, HIGH);
        digitalWrite(RL_NI3, HIGH);
        pcf8575.write(5, HIGH);
        pcf8575.write(6, LOW);
    } else {
        digitalWrite(RL_NI2, LOW);
        digitalWrite(RL_NI3, LOW);
        pcf8575.write(5, HIGH);
        pcf8575.write(6, HIGH);
    }
}

void clearEEPROM() {
    // ล้างข้อมูล EEPROM (ใช้เมื่อต้องการ Reset)
    for (int i = 0; i < 32; i += 4) {
        EEPROM.writeInt(i, -1);
    }
    EEPROM.commit();
    Serial.println("EEPROM cleared");
}



/***********************************************************************

 * FUNCTION:    setup                                                  

 * DESCRIPTION: setup process

 * PARAMETERS:  nothing

 * RETURNED:    nothing

 ***********************************************************************/

void setup()

{

  Serial.begin(115200);

   if (!EEPROM.begin(EEPROM_SIZE)) {
        Serial.println("Failed to initialize EEPROM");
    } else {
        Serial.println("EEPROM initialized successfully");
        loadStateFromEEPROM();  // กู้คืนสถานะจาก EEPROM
    }

  Wire.begin(21,22);

  // ตรวจสอบว่าสามารถเชื่อมต่อกับ PCF8575 ได้หรือไม่
    if (pcf8575.begin()) {
    Serial.println("PCF8575 is ready!");
    } else {
    Serial.println("PCF8575 not found. Please check wiring and I2C address.");
    }

  // ตั้งค่าเริ่มต้นให้ขา P0 เป็น HIGH เพื่อให้ LED ดับ (Active LOW)

  pcf8575.write(0, HIGH);

  pcf8575.write(1, HIGH); // LED Relay 1 ON Direction Fan

  pcf8575.write(2, HIGH); // LED Relay 1 OFF ONE Direction Fan

  pcf8575.write(3, HIGH); // LED ONE Direction Fan

  pcf8575.write(4, HIGH); // LED TWO Direction Fan

  pcf8575.write(5, HIGH); // LED Blow OUT

  pcf8575.write(6, HIGH); // LED Blow IN

  pinMode(LED_PIN, OUTPUT);



  // pinMode(LED_IN,OUTPUT);

  // pinMode(LED_OUT,OUTPUT);

  pinMode(RL_NI1,OUTPUT);

  pinMode(RL_NI2,OUTPUT);

  pinMode(RL_NI3,OUTPUT);  

  // pinMode(BUZZER,OUTPUT);

  // _bz();



  pinMode(SW_Man,INPUT);

  pinMode(SW_Auto,INPUT);

  pinMode(SW_INOUT,INPUT);

  pinMode(SW_RELAY1, INPUT);

  pinMode(SW_TOGGLE, INPUT);

  pinMode(DIO0_PIN, INPUT);



  // ตั้งค่าเริ่มต้น Relay และ LED ให้ปิด

  digitalWrite(RL_NI1, LOW);

  digitalWrite(RL_NI2, LOW);

  digitalWrite(RL_NI3, LOW);

  digitalWrite(LED_PIN, LOW);

  // digitalWrite(LED_PIN, LOW);

  // noTone(BUZZER); // ปิดเสียงลำโพงในตอนเริ่มต้น



  // เริ่มต้น LoRa

  Serial.print("[SX1278 Slave] Initializing ... ");

  int state = lora.begin();

  if (state == RADIOLIB_ERR_NONE) {

    Serial.println("success!");

    lora.setFrequency(433.0);

    lora.setSpreadingFactor(12);

    lora.setBandwidth(125.0);

    lora.setCodingRate(5);

    lora.setOutputPower(17);

   

    // ตั้งค่า LoRa Receiver

    attachInterrupt(digitalPinToInterrupt(DIO0_PIN), setLoRaFlag, RISING);

    lora.startReceive(); // สั่งให้เริ่มรับข้อมูล

    Serial.println("[LoRa] Entering receive mode.");

  } else {

    Serial.print("failed, code ");

    Serial.println(state);

    while (true);

  }



  pinMode(AC_LOAD, OUTPUT);

  pinMode(zero_cross_detect, INPUT_PULLUP);

  attachInterrupt(zero_cross_detect, zero_crosss_int, RISING);

  digitalWrite(AC_LOAD, LOW);



  // สร้าง Task ใหม่สำหรับ Dimmer และเก็บ TaskHandle ไว้ในตัวแปร DimmerTask

  xTaskCreate(

    DimmerFunction,

    "DimmerTask",

    2048,

    NULL,

    2,

    &DimmerTask

  );

}



/***********************************************************************

 * FUNCTION:    zero_crosss_int

 * DESCRIPTION: Input zero crossing trig

 * PARAMETERS:  nothing

 * RETURNED:    nothing

 ***********************************************************************/

// void zero_crosss_int() // function to be fired at the zero crossing to dim the light

// {

//     zero_cross = 1;

//     // digitalWrite(AC_LOAD,LOW);

// }



/***********************************************************************

 * FUNCTION:    loop

 * DESCRIPTION: loop process

 * PARAMETERS:  nothing

 * RETURNED:    nothing

 ***********************************************************************/

void loop()

{

  static int last_mode = -1; // -1: ยังไม่กำหนด, 0: OFF, 1: Manual, 2: Auto

  static int last_sw_inout = LOW;

  // static bool relay1_state = false;

  static int relay1_state = 0;

  static int toggle_state = 0;

  static int last_sw_toggle = LOW;

  static int last_sw_relay1 = LOW;

  static int _state = 0; // ย้าย _state มาที่นี่

  // เพิ่มตัวแปรสำหรับตรวจจับการเปลี่ยนแปลงสถานะ
    static int prev_relay1_state = -1;
    static int prev_toggle_state = -1;
    static int prev_inout_state = -1;
    static int prev_mode = -1;



  // กำหนดตัวแปรสำหรับควบคุมการหน่วงเวลาแบบ non-blocking

  unsigned long lastDebounceTime = 0; // เวลาล่าสุดที่มีการกดปุ่ม

  const long debounceDelay = 200;      // ระยะเวลาหน่วง (200 มิลลิวินาที)



  int current_mode = 0; // OFF



  if (digitalRead(SW_Man)) {

    current_mode = 1; // Manual

  } else if (digitalRead(SW_Auto)) {

    current_mode = 2; // Auto

  }



  // แสดงข้อความเมื่อสถานะเปลี่ยน

  if (current_mode != last_mode) {

    if (current_mode == 0) {

        Serial.printf("OFF MODE\r\n");

        _off();

    }

    else if (current_mode == 1) {
    Serial.printf("Manual Mode\r\n");
        // _bz();
        // สั่งปิด Relay และรีเซ็ตสถานะทั้งหมดเมื่อเข้าสู่ Manual Mode
        // _off();
    toggle_state = 0;
    relay1_state = 0;
    last_sw_inout = LOW;
    _state = 0;

    }

    else if (current_mode == 2) {
    Serial.printf("Auto Mode\r\n");
    toggle_state = 0;
    relay1_state = 0;
    last_sw_inout = LOW;
    _state = 0;

    }
    // บันทึกลง EEPROM เมื่อโหมดเปลี่ยน
    saveStateToEEPROM();
    last_mode = current_mode;

  }



  // ทำงานตามโหมด

  if (current_mode == 1) {

    // Manual Mode: ใส่โค้ดควบคุม Relay ด้วยปุ่ม

    // ...โค้ด Manual Mode ตามเดิม...



//   static int _state = 0;

//   static int last_sw_inout = LOW;



//   static bool relay1_state = false; // ย้ายตัวแปรนี้มาไว้ด้านบน



//   static int toggle_state = 0; // 0: ทั้งหมด OFF, 1: Relay1 ON, 2: Relay1 OFF, 3: Relay2 ON, 4: Relay2 OFF

//   static int last_sw_toggle = LOW;

 



  if (digitalRead(SW_Man)) {

    // Serial.printf("Manaul Mode\n\r");

    // delay(1000); // ป้องกันการกดปุ่มซ้ำเร็วเกินไป



//   static int last_sw_relay1 = LOW;

//   int current_sw_relay1 = digitalRead(SW_RELAY1);



//   // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

//   if (current_sw_relay1 == HIGH && last_sw_relay1 == LOW) {

//     if (digitalRead(RL_NI2) == LOW && digitalRead(RL_NI3) == LOW) {

//         relay1_state = !relay1_state;

//         if (relay1_state) {

//             digitalWrite(RL_NI1, HIGH);

//             Serial.println("LED ON");

//             pcf8575.write(1, LOW);

//             pcf8575.write(2, HIGH);

//             playBeep(100, 1);

//             time_delay_us = PERCENT_to_TIME(95);

//             Serial.printf("Relay 1 ON\n\r");

//         } else {

//             digitalWrite(RL_NI1, LOW);

//             Serial.println("LED OFF");

//             pcf8575.write(1, HIGH);

//             pcf8575.write(2, LOW);

//             playBeep(100, 1);

//             time_delay_us = PERCENT_to_TIME(0);

//             Serial.printf("Relay 1 OFF\n\r");

//         }

//         delay(200);  

//     } else {

//         Serial.printf("Relay 1 cannot be toggled while Relay 2 or 3 is ON\n\r");

//     }

// }

// last_sw_relay1 = current_sw_relay1;





// int current_sw_relay1 = digitalRead(SW_RELAY1);

// // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

// if (current_sw_relay1 == HIGH && last_sw_relay1 == LOW) {

//     relay1_state++;

//     if (relay1_state == 1) {

//         digitalWrite(RL_NI1, HIGH);

//         digitalWrite(RL_NI2, LOW);

//         digitalWrite(RL_NI3, LOW);

//         Serial.println("LED ON");

//         pcf8575.write(1, LOW);

//         pcf8575.write(2, HIGH);

//         playBeep(100, 1);

//         time_delay_us = PERCENT_to_TIME(95);

//         Serial.printf("Relay 1 ON\n\r");

//     }  else if (relay1_state == 2) {

//         digitalWrite(RL_NI1, LOW);

//         digitalWrite(RL_NI2, LOW);

//         digitalWrite(RL_NI3, LOW);

//         Serial.println("LED OFF");

//         pcf8575.write(1, HIGH);

//         pcf8575.write(2, LOW);

//         playBeep(100, 1);

//         time_delay_us = PERCENT_to_TIME(0);

//         Serial.printf("Relay OFF\n\r");

//         relay1_state = 0;

//     }

//     // delay(200);

// }

// last_sw_relay1 = current_sw_relay1;





// สลับ Relay 1 และ 2 ด้วยปุ่ม SW_TOGGLE

int current_sw_toggle = digitalRead(SW_TOGGLE);

// เช็คสถานะ Relay 1 ก่อน

    if (digitalRead(RL_NI1) == LOW && digitalRead(RL_NI2) == LOW && digitalRead(RL_NI3) == LOW) {

// ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

if (current_sw_toggle == HIGH && last_sw_toggle == LOW) {

    toggle_state++;

    if (toggle_state == 1) {

        digitalWrite(RL_NI1, HIGH);

        digitalWrite(RL_NI2, LOW);

        digitalWrite(RL_NI3, LOW);

        // pcf8575.write(0, LOW);

        // beepPCF8575(600);

        // pcf8575.write(0, HIGH);

        pcf8575.write(1, LOW);

        pcf8575.write(2, HIGH);

        pcf8575.write(3, LOW);

        pcf8575.write(4, HIGH);

        pcf8575.write(5, HIGH);

        time_delay_us = PERCENT_to_TIME(20);

        Serial.printf("Relay 1 ON\n\r");

    } else if (toggle_state == 2) {

        digitalWrite(RL_NI1, LOW);

        digitalWrite(RL_NI2, HIGH);

        digitalWrite(RL_NI3, LOW);

        // pcf8575.write(0, LOW);

        // beepPCF8575(600);

        // pcf8575.write(0, HIGH);

        pcf8575.write(1, HIGH);

        pcf8575.write(2, HIGH);

        pcf8575.write(3, HIGH);

        pcf8575.write(4, LOW);

        pcf8575.write(5, LOW);

        time_delay_us = PERCENT_to_TIME(0);

        Serial.printf("Relay 2 ON\n\r");

        toggle_state = 0;

    }

    // delay(200);

  }

}

last_sw_toggle = current_sw_toggle;



    int current_sw_inout = digitalRead(SW_INOUT);



    // เช็คสถานะ Relay 1 ก่อน

    if (digitalRead(RL_NI1) == LOW) { // Relay 1 OFF ถึงจะกด SW_INOUT ได้

      // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)



    // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

    if (current_sw_inout == HIGH && last_sw_inout == LOW) {

      _state++;

      if (_state == 1) {

        Serial.printf(" FAN OUT\r\n");

        digitalWrite(RL_NI2, HIGH);

        digitalWrite(RL_NI3, LOW);

        digitalWrite(RL_NI1, LOW);

        // pcf8575.write(0, LOW);

        // beepPCF8575(300);

        // pcf8575.write(0, HIGH);

        pcf8575.write(5, LOW);

        pcf8575.write(6, HIGH);

        time_delay_us = PERCENT_to_TIME(0);

      } else if (_state == 2) {

        Serial.printf(" FAN IN\r\n");

        digitalWrite(RL_NI2, HIGH);

        digitalWrite(RL_NI3, HIGH);

        digitalWrite(RL_NI1, LOW);

        // pcf8575.write(0, LOW);

        // beepPCF8575(300);

        // pcf8575.write(0, HIGH);

        pcf8575.write(5, HIGH);

        pcf8575.write(6, LOW);

        time_delay_us = PERCENT_to_TIME(0);

      } else {

        digitalWrite(RL_NI2, LOW);

        digitalWrite(RL_NI3, LOW);

        digitalWrite(RL_NI1, LOW);

        // pcf8575.write(0, LOW);

        // beepPCF8575(300);

        // pcf8575.write(0, HIGH);

        pcf8575.write(5, HIGH);

        pcf8575.write(6, HIGH);

        Serial.printf(" Relay OFF\r\n");

        time_delay_us = PERCENT_to_TIME(0);

        _state = 0;

      }

      Serial.printf("debug var state: %d \r\n", _state);

      // delay(200);

    }

  }

    last_sw_inout = current_sw_inout;

  } else {

    // _off();

    // _state = 0;

    last_sw_inout = LOW;

  }



int current_sw_relay1 = digitalRead(SW_RELAY1);

// เช็คสถานะ Relay 2 ก่อน

if (digitalRead(RL_NI2) == LOW) {

    // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

    if (current_sw_relay1 == HIGH && last_sw_relay1 == LOW) {

    relay1_state++;

    if (relay1_state == 1) {

        digitalWrite(RL_NI1, HIGH);

        digitalWrite(RL_NI2, LOW);

        digitalWrite(RL_NI3, LOW);

        Serial.println("LED ON");

        // pcf8575.write(0, LOW);

        // beepPCF8575(300);

        // pcf8575.write(0, HIGH);

        pcf8575.write(1, LOW);

        pcf8575.write(2, HIGH);

        // playBeep(100, 1);

        time_delay_us = PERCENT_to_TIME(20);

        Serial.printf("Relay 1 ON\n\r");

    }  else if (relay1_state == 2) {

        digitalWrite(RL_NI1, LOW);

        digitalWrite(RL_NI2, LOW);

        digitalWrite(RL_NI3, LOW);

        Serial.println("LED OFF");

        // pcf8575.write(0, LOW);

        // beepPCF8575(300);

        // pcf8575.write(0, HIGH);

        pcf8575.write(1, HIGH);

        pcf8575.write(2, LOW);

        // playBeep(100, 1);

        time_delay_us = PERCENT_to_TIME(0);

        Serial.printf("Relay OFF\n\r");

        relay1_state = 0;

    }

    // delay(200);

  }

}

last_sw_relay1 = current_sw_relay1;

if (relay1_state != prev_relay1_state || 
            toggle_state != prev_toggle_state || 
            _state != prev_inout_state) {
            
            saveStateToEEPROM();
            prev_relay1_state = relay1_state;
            prev_toggle_state = toggle_state;
            prev_inout_state = _state;
        }






//   static int last_sw_relay1 = LOW;

//   int current_sw_relay1 = digitalRead(SW_RELAY1);



//   // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

//   if (current_sw_relay1 == HIGH && last_sw_relay1 == LOW) {

//     // เช็คว่า Relay 2 และ 3 ต้อง OFF ก่อน

//     if (digitalRead(RL_NI2) == LOW && digitalRead(RL_NI3) == LOW) {

//         // สลับสถานะ Relay 1

//         relay1_state = !relay1_state;

//         if (relay1_state) {

//             digitalWrite(RL_NI1, HIGH);

//             playBeep(200, 1);

//             Serial.printf("Relay 1 ON\n\r");

//         } else {

//             digitalWrite(RL_NI1, LOW);

//             playBeep(200, 1);

//             Serial.printf("Relay 1 OFF\n\r");

//         }

//     } else {

//         Serial.printf("Relay 1 cannot be toggled while Relay 2 or 3 is ON\n\r");

//     }

// }

// last_sw_relay1 = current_sw_relay1;





// int current_sw_toggle = digitalRead(SW_TOGGLE);



// // ตรวจจับขอบขาขึ้น (จาก LOW เป็น HIGH)

// if (current_sw_toggle == HIGH && last_sw_toggle == LOW) {

//     toggle_state++;

//     if (toggle_state == 1) {

//         digitalWrite(RL_NI1, HIGH);

//         digitalWrite(RL_NI2, LOW);

//         digitalWrite(RL_NI3, LOW);

//         playBeep(500, 1);

//         Serial.printf("Relay 1 ON\n\r");

//     } else if (toggle_state == 2) {

//         digitalWrite(RL_NI1, LOW);

//         digitalWrite(RL_NI2, LOW);

//         digitalWrite(RL_NI3, LOW);

//         playBeep(500, 1);

//         Serial.printf("Relay 1 OFF\n\r");

//     } else if (toggle_state == 3) {

//         digitalWrite(RL_NI1, LOW);

//         digitalWrite(RL_NI2, HIGH);

//         digitalWrite(RL_NI3, LOW);

//         playBeep(500, 1);

//         Serial.printf("Relay 2 ON\n\r");

//         toggle_state = 0; // วนกลับไปเริ่มใหม่

//    }

// }

// last_sw_toggle = current_sw_toggle;



    } else if (current_mode == 2) {

    // Auto Mode: รับคำสั่งจาก LoRa เท่านั้น

    // static int last_command = -1;



    // เพิ่มตัวแปรจำสถานะ Relay ล่าสุดไว้ด้านบน loop

    static int last_relay1_state = -1;

    static int last_relay2_state = -1;

    static int last_relay3_state = -1;



    if (loraPacketReceived) {

      loraPacketReceived = false;

      String message;

      int state = lora.readData(message);



      if (state == RADIOLIB_ERR_NONE) {

        int command = message.toInt();



        // ตรวจสอบและแสดงเฉพาะเมื่อสถานะเปลี่ยน

        switch (command) {

          case 1:

              digitalWrite(LED_PIN, HIGH);

              Serial.println("-> Command received: Turn LED ON");

              break;

            case 0:

              digitalWrite(LED_PIN, LOW);

              Serial.println("-> Command received: Turn LED OFF");

              break;

          case 2: // Relay 1 ON

            if (last_relay1_state != 1) {

                Serial.println("-> Command received: Turn RELAY 1 ON");

                last_relay1_state = 1;

                digitalWrite(RL_NI1, HIGH);

                digitalWrite(RL_NI2, LOW);

                pcf8575.write(1, LOW);

                pcf8575.write(2, HIGH);

                pcf8575.write(3, LOW);

                time_delay_us = PERCENT_to_TIME(20);

            }

            break;

          case 3: // Relay 1 OFF

            if (last_relay1_state != 0) {

                Serial.println("-> Command received: Turn RELAY 1 OFF");

                last_relay1_state = 0;

                digitalWrite(RL_NI1, LOW);

                pcf8575.write(1, HIGH);

                pcf8575.write(2, LOW);

                pcf8575.write(3, LOW);

                time_delay_us = PERCENT_to_TIME(0);

              }

            break;

          case 4: // Relay 2 ON

            if (last_relay2_state != 1) {

                Serial.println("-> Command received: Turn RELAY 2 ON");

                last_relay2_state = 1;

                digitalWrite(RL_NI1, LOW);

                digitalWrite(RL_NI2, HIGH);

                pcf8575.write(5, LOW);

                pcf8575.write(6, HIGH);

                // pcf8575.write(2, HIGH);

            }

            break;

          case 5: // Relay 2 OFF

            if (last_relay2_state != 0) {

                Serial.println("-> Command received: Turn RELAY 2 OFF");

                last_relay2_state = 0;

                digitalWrite(RL_NI2, LOW);

                pcf8575.write(5, HIGH);

                pcf8575.write(6, HIGH);

            }

            break;

            case 8: // Relay 2,3 ON = Blow IN

            if (last_relay3_state != 1 ) {

                Serial.println("-> Command received: Turn RELAY 2-3 ON");

                // last_relay2_state = 1;

                last_relay3_state = 1;

                digitalWrite(RL_NI2, HIGH);

                digitalWrite(RL_NI3, HIGH);

                pcf8575.write(5, HIGH);

                pcf8575.write(6, LOW);

            }

            break;

            case 9: // Relay 2,3 OFF

            if (last_relay3_state != 0 ) {

                Serial.println("-> Command received: Turn RELAY 2-3 OFF");

                // last_relay2_state = 0;

                last_relay3_state = 0;

                digitalWrite(RL_NI2, LOW);

                digitalWrite(RL_NI3, LOW);

                pcf8575.write(5, HIGH);

                pcf8575.write(6, HIGH);

            }

            break;

            case 6: // ONE Directional Fan ON



                pcf8575.write(2, LOW);

                pcf8575.write(3, LOW);

                pcf8575.write(4, HIGH);

                pcf8575.write(5, HIGH);

                pcf8575.write(6, HIGH);



            break;

            case 7: // TWO Directional Fan ON

                pcf8575.write(2, HIGH);

                pcf8575.write(3, HIGH);

                pcf8575.write(4, LOW);

                pcf8575.write(5, HIGH);

                pcf8575.write(6, HIGH);

            break;

          default:

            Serial.println("-> Unknown command received.");

            break;

        }

      }

      lora.startReceive();
      // บันทึกคำสั่งล่าสุดลง EEPROM
            EEPROM.writeInt(EEPROM_LAST_COMMAND_ADDR, command);
            saveStateToEEPROM();


    }

  }

  // else {

  //   // OFF MODE: ปิดทุก Relay

  //   // _off();

  // }

  // start();

}

void printEEPROMStatus() {
    // แสดงสถานะปัจจุบันใน EEPROM
    Serial.println("=== EEPROM Status ===");
    Serial.printf("Mode: %d\n", EEPROM.readInt(EEPROM_MODE_ADDR));
    Serial.printf("Relay1: %d\n", EEPROM.readInt(EEPROM_RELAY1_ADDR));
    Serial.printf("Relay2: %d\n", EEPROM.readInt(EEPROM_RELAY2_ADDR));
    Serial.printf("Toggle: %d\n", EEPROM.readInt(EEPROM_TOGGLE_ADDR));
    Serial.printf("InOut: %d\n", EEPROM.readInt(EEPROM_INOUT_ADDR));
    Serial.printf("Dimmer: %d%%\n", EEPROM.readInt(EEPROM_DIMMER_ADDR));
    Serial.printf("Last Command: %d\n", EEPROM.readInt(EEPROM_LAST_COMMAND_ADDR));
    Serial.println("===================");
}

// void start()

// {

//   // if (zero_cross){

//         /* Run */ //สั่งทำงาน

//         delayMicroseconds((uint32_t)time_delay_us);

//         digitalWrite(AC_LOAD, HIGH);

//         delayMicroseconds(2000);

//         zero_cross = 0;

//         digitalWrite(AC_LOAD, LOW);

//     }



// float PERCENT_to_TIME(int value)

// {

//     float _percent_value;



//     _percent_value = 0.01 - ((float)value * 0.01 / 100); // 1 Cycle มี 50Hz = 20mS คิดที่ Half cycle 100Hz = 10mS~ 0.01s

//     // _percent_value = 0.0083 - ((float)value * 0.0083 / 100); // 1 Cycle มี 60Hz = 16.66mS คิดที่ Half cycle 120Hz = 8.33mS~ 0.0083s

//     _percent_value = _percent_value * 1000000;



//     return _percent_value;

// }



// void _off(){

//     digitalWrite(RL_NI1,0);

//     digitalWrite(RL_NI2,0);

//     digitalWrite(RL_NI3,0);

//     pcf8575.write(1, HIGH);

//     pcf8575.write(2, HIGH);

//     pcf8575.write(3, HIGH);

//     pcf8575.write(4, HIGH);

//     pcf8575.write(5, HIGH);

//     pcf8575.write(6, HIGH);

//     // time_delay_us = PERCENT_to_TIME(0);

//     // digitalWrite(LED_IN,0);

//     // digitalWrite(LED_OUT,0);

//     // Serial.printf("OFF MODE\r\n");

// }



// void _bz(){

//         digitalWrite(BUZZER,1);

//          delay(100);

//          digitalWrite(BUZZER,0);

//          delay(200);

//          digitalWrite(BUZZER,1);

//          delay(100);

//          digitalWrite(BUZZER,0);

//          delay(200);

// }