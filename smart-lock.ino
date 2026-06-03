/*
 * Smart Lock – Fully Non-Blocking State Machine
 * Hardware: Arduino UNO, LCD (0x20), keypad, servo, ultrasonic, LEDs, PIR
 */

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Servo.h>
#include <Keypad.h>

// -------------------- HARDWARE --------------------
LiquidCrystal_I2C lcd(0x20, 16, 2);
Servo doorServo;

constexpr byte ROWS = 4, COLS = 3;
char keys[ROWS][COLS] = {
    {'1','2','3'},
    {'4','5','6'},
    {'7','8','9'},
    {'*','0','#'}
};

byte    rowPins[ROWS] = {2, 3, 4, 5};
byte    colPins[COLS] = {6, 7, A0};
Keypad  keypad        = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

constexpr int servoPin = 8;
constexpr int redLed   = 13;
constexpr int greenLed = 12;
constexpr int pirPin   = 9;
constexpr int trigPin  = 10;
constexpr int echoPin  = 11;

constexpr const char* PASSWORD      = "1234";
constexpr byte        PASS_LEN      = 4;
constexpr float       SAFE_DISTANCE = 40.0;

// -------------------- STATE MACHINE --------------------
enum SystemState { SLEEP, WAKE, ENTER_PW, WRONG_PW, OPENING, DOOR_OPEN, CLOSING };
SystemState currentState = SLEEP;

// ENTER_PW & WRONG_PW state variables
char          inputBuffer[5] = "";
byte          inputIndex     = 0;
unsigned long lastKeyTime    = 0;

// WRONG_PW blink variables
unsigned long wrongPwStartTime = 0;
bool          wrongPwLedIsOn   = false;

// WAKE state timer
unsigned long wakeStartTime = 0;

// DOOR_OPEN & CLOSING state variables
unsigned long doorOpenStartTime   	 = 0;
constexpr unsigned long MAX_OPEN_MS  = 5000;
bool          personWasDetected      = false;
unsigned long personDetectedTime     = 0;
unsigned long doorLastUltraUpdate    = 0;
unsigned long doorLastSerial         = 0;
bool          sensorErrorShown       = false;
unsigned long closeSafetyTimer       = 0;

// PIR edge detection
bool pirWasLow = true;

// Non-blocking Servo variables
int           servoPos       = 180;
int           servoTarget    = 180;
unsigned long servoStepTimer = 0;
constexpr int SERVO_STEP_MS  = 30;
constexpr int SERVO_STEP_DEG = 10;

// System Timing Constants
constexpr int WAKE_DISPLAY_MS   = 1500;
constexpr int KEYPAD_TIMEOUT_MS = 3000;
constexpr int ULTRA_POLL_MS     = 200;
constexpr int WRONG_PW_LED_MS   = 150;

// -------------------- HELPER FUNCTIONS --------------------

void enterSleepMode() {
    currentState = SLEEP;
    lcd.clear();
    lcd.noBacklight();
    Serial.println(F("Proteus might have simulation problems"));
    Serial.println(F("[STATE] SLEEP - Re-armed"));
}


void updateServo() {
    if (servoPos == servoTarget) return;

    if (millis() - servoStepTimer >= SERVO_STEP_MS) {
        servoStepTimer = millis();

        if (servoPos < servoTarget) {
            servoPos = min(servoPos + SERVO_STEP_DEG, servoTarget);
        } else {
            servoPos = max(servoPos - SERVO_STEP_DEG, servoTarget);
        }

        doorServo.write(servoPos);
    }
}

// -------------------- SETUP --------------------
void setup() {
    Serial.begin(9600);
    Serial.println(F("\n=== SMART DOOR LOCK - STATE MACHINE ==="));

    lcd.init();
    lcd.backlight();
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("SIMULATION");
    delay(500);
    lcd.clear();

    doorServo.attach(servoPin);
    doorServo.write(servoPos);
    Serial.println(F("[SERVO] Locked (180°)"));

    pinMode(redLed, OUTPUT);
    pinMode(greenLed, OUTPUT);
    pinMode(pirPin, INPUT);
    pinMode(trigPin, OUTPUT);
    pinMode(echoPin, INPUT);

    digitalWrite(redLed, LOW);
    digitalWrite(greenLed, LOW);

    enterSleepMode();
}

// -------------------- SENSOR FUNCTIONS --------------------
float getDistance() {
    digitalWrite(trigPin, LOW);
    delayMicroseconds(2);
    digitalWrite(trigPin, HIGH);
    delayMicroseconds(10);
    digitalWrite(trigPin, LOW);
    long duration = pulseIn(echoPin, HIGH, 30000);
    if (duration == 0) {
        return -1.0;  // sensor is damaged
    }
    return duration * 0.034 / 2.0;
}

// -------------------- UI HELPERS --------------------
void showPasswordScreen() {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("PASSWORD:      ");
    lcd.setCursor(0, 1);
    for (byte i = 0; i < inputIndex; i++) {
        lcd.print('*');
    }
}

void clearPassword() {
    inputIndex = 0;
    inputBuffer[0] = '\0';
    Serial.println(F("[KEY] Cleared"));
    showPasswordScreen();
}

// -------------------- STATE HANDLERS --------------------

void handleSleep() {
    if (digitalRead(pirPin) == LOW) {
        pirWasLow = true;
    }

    if (pirWasLow && digitalRead(pirPin) == HIGH) {
        pirWasLow = false;
        Serial.println(F("[PIR] Motion detected - Waking"));

        lcd.backlight();
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Motion detected!");
        lcd.setCursor(0, 1);
        lcd.print("Wake up...     ");

        currentState = WAKE;
        wakeStartTime = millis();
    }
}

void handleWake() {
    if (millis() - wakeStartTime >= WAKE_DISPLAY_MS) {
        currentState = ENTER_PW;
        inputIndex = 0;
        inputBuffer[0] = '\0';
        lastKeyTime = millis();
        showPasswordScreen();
        Serial.println(F("[STATE] ENTER_PW - Ready"));
    }
}

void handleEnterPassword() {
    if (millis() - lastKeyTime > KEYPAD_TIMEOUT_MS) {
        Serial.println(F("[TIMEOUT] No key - Back to SLEEP"));
        enterSleepMode();
        return;
    }

    char key = keypad.getKey();
    if (key != NO_KEY) {
        lastKeyTime = millis();
        Serial.print(F("[KEY] "));
        Serial.println(key);

        if (key == '#') {
            Serial.print(F("[BUFFER] Current: \""));
            Serial.print(inputBuffer);
            Serial.println(F("\""));

            if (strcmp(inputBuffer, PASSWORD) == 0) {
                Serial.println(F("[PASSWORD] Correct"));

                currentState = OPENING;
                digitalWrite(greenLed, HIGH);
                servoTarget = 0;
                lcd.clear();
                lcd.setCursor(0, 0);
                lcd.print("Unlocking...   ");

            } else {
                // Transition to WRONG_PW state
                Serial.println(F("[PASSWORD] Incorrect"));
                lcd.clear();
                lcd.setCursor(0, 0);
                lcd.print("CODE INCORRECT ");
                lcd.setCursor(0, 1);
                lcd.print("TRY AGAIN      ");

                digitalWrite(redLed, HIGH);
                wrongPwStartTime = millis();
                wrongPwLedIsOn = true;
                currentState = WRONG_PW;
            }
        } else if (key == '*') {
            clearPassword();
        } else if (inputIndex < PASS_LEN) {
            inputBuffer[inputIndex++] = key;
            inputBuffer[inputIndex] = '\0';
            lcd.setCursor(0, 1);
            for (byte i = 0; i < inputIndex; i++) {
                lcd.print('*');
            }
            Serial.print(F("[BUFFER] "));
            Serial.println(inputBuffer);
        } else {
            Serial.println(F("[BUFFER] Full (4 digits max)"));
        }
    }
}

void handleWrongPassword() {
    unsigned long now = millis();

    if (wrongPwLedIsOn) {
        // LED ON, wait 150ms
        if (now - wrongPwStartTime >= WRONG_PW_LED_MS) {
            digitalWrite(redLed, LOW);
            wrongPwStartTime = now;
            wrongPwLedIsOn = false;
        }
    } else {
        // LED OFF, waiting 150ms
        if (now - wrongPwStartTime >= WRONG_PW_LED_MS) {
            inputIndex = 0;
            inputBuffer[0] = '\0';
            showPasswordScreen();
            lastKeyTime = now; // Reset keypad timeout
            currentState = ENTER_PW;
        }
    }
}

void handleOpening() {
    updateServo();

    if (servoPos == servoTarget) {
        digitalWrite(greenLed, LOW);
        Serial.println(F("[DOOR] open"));

        // DOOR_OPEN state context
        doorOpenStartTime   = millis();
        personWasDetected   = false;
        personDetectedTime  = 0;
        doorLastUltraUpdate = 0;
        doorLastSerial      = 0;
        sensorErrorShown    = false;
        closeSafetyTimer    = 0;

        currentState = DOOR_OPEN;
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Door open      ");
        lcd.setCursor(0, 1);
        lcd.print("Clear to close ");
    }
}

void handleDoorOpen() {
    unsigned long now = millis();

    if (now - doorLastUltraUpdate >= ULTRA_POLL_MS) {
        doorLastUltraUpdate = now;
        float dist = getDistance();

        bool personInWay;
        if (dist < 0.0) {
            personInWay = true;
            if (!sensorErrorShown) {
                Serial.println(F("[ULTRASONIC] Sensor error"));
                sensorErrorShown = true;
            }
        } else {
            personInWay = (dist <= SAFE_DISTANCE);
            sensorErrorShown = false;
        }

        if (personInWay) {
            if (!personWasDetected) {
                personDetectedTime = now;
                personWasDetected = true;
                Serial.println(F("[SAFETY] Person detected - TIMER PAUSED"));
            }

            digitalWrite(redLed, HIGH);
            lcd.setCursor(0, 1);
            lcd.print("Person in way  ");
        } else {
            if (personWasDetected) {
                unsigned long pauseDuration = now - personDetectedTime;
                doorOpenStartTime += pauseDuration;
                personWasDetected = false;

                digitalWrite(redLed, LOW);
                Serial.println(F("[SAFETY] Path clear - TIMER RESUMED"));
            }
        }

        unsigned long effectiveElapsed;
        if (personInWay) {
            effectiveElapsed = personDetectedTime - doorOpenStartTime;
        } else {
            effectiveElapsed = now - doorOpenStartTime;
        }

        int secLeft = max(1, (int)((MAX_OPEN_MS - effectiveElapsed) / 1000));
        lcd.setCursor(0, 0);
        lcd.print("Open   ");
        lcd.print(secLeft);
        lcd.print("s      ");

        if (now - doorLastSerial >= 1000) {
            doorLastSerial = now;
            Serial.print(F("[ULTRASONIC] Dist="));
            if (dist >= 0.0) {
                Serial.print(dist);
                Serial.print(F("cm"));
            } else {
                Serial.print(F("ERROR"));
            }
            Serial.print(F(" | Person="));
            Serial.print(personInWay ? F("YES") : F("NO"));
            Serial.print(F(" | Time left="));
            Serial.print(secLeft);
            Serial.println(F("s"));
        }

        if (!personInWay && effectiveElapsed >= MAX_OPEN_MS) {
            Serial.println(F("[SAFETY] Max open time reached - closing"));
            digitalWrite(redLed, LOW);

            currentState = CLOSING;
            digitalWrite(redLed, HIGH);
            servoTarget = 180;
            lcd.clear();
            lcd.setCursor(0, 0);
            lcd.print("Closing door... ");
            lcd.setCursor(0, 1);
            lcd.print("                ");

        } else if (!personInWay) {
            lcd.setCursor(0, 1);
            lcd.print("Clear to close ");
        }
    }
}

void handleClosing() {
    unsigned long now = millis();

    if (now - closeSafetyTimer >= ULTRA_POLL_MS) {
        closeSafetyTimer = now;

        float dist = getDistance();
        bool personInWay = (dist < 0.0) || (dist <= SAFE_DISTANCE);

        if (personInWay) {
            Serial.println(F("[SAFETY] Person detected while closing - reversing!"));
            lcd.clear();
            lcd.setCursor(0, 0);
            lcd.print("PERSON IN WAY! ");
            lcd.setCursor(0, 1);
            lcd.print("RE-OPENING...  ");

            digitalWrite(redLed, HIGH);

            servoTarget = 0;
            currentState = OPENING;
            return;
        }
    }

    updateServo();

    if (servoPos == servoTarget) {
        digitalWrite(redLed, LOW);
        Serial.println(F("[DOOR] locked"));
        enterSleepMode();
    }
}

// -------------------- MAIN LOOP --------------------
void loop() {
    switch (currentState) {
        case SLEEP:
            handleSleep();
            break;
        case WAKE:
            handleWake();
            break;
        case ENTER_PW:
            handleEnterPassword();
            break;
        case WRONG_PW:
            handleWrongPassword();
            break;
        case OPENING:
            handleOpening();
            break;
        case DOOR_OPEN:
            handleDoorOpen();
            break;
        case CLOSING:
            handleClosing();
            break;
    }
}