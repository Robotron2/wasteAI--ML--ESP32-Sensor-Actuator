#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ESP32Servo.h>
#include <Wire.h> // I2C communication library
#include <LiquidCrystal_I2C.h> // Library for I2C LCDs
#include <ESPmDNS.h> // DNS service for OTA
#include <WiFiUdp.h> // UDP for OTA
#include <ArduinoOTA.h> // Core OTA library

// --- Configuration ---
// Wi-Fi credentials
const char* ssid = "NetworkSSID";
const char* password = "Password";

// WebSocket server IP and port
const char* host = "192.168.0.184"; //  Your FastAPI server IP
const uint16_t port = 8000;
const char* ws_path = "/ws/sensor"; // WebSocket path for the sensor client
const int zeroPos = 50;
const int openPos = 180;

// Pin configuration
#define TRIG_PIN 4  // Ultrasonic sensor trigger pin
#define ECHO_PIN 5  // Ultrasonic sensor echo pin
#define SERVO_PIN 13 // Servo motor control pin
#define SDA_PIN 21   // I2C SDA pin for the Node32s
#define SCL_PIN 22   // I2C SCL pin for the Node32s

WebSocketsClient webSocket;
Servo myServo;

const long TRIGGER_DISTANCE_CM = 20; // Object detection distance (20cm)
bool objectDetectedPreviously = false; // State to prevent repeated "object_detected" sends
bool sensingPaused = false; // Flag to control when sensing is active

unsigned long lastDistanceCheckTime = 0;
const unsigned long DISTANCE_CHECK_INTERVAL_MS = 500; // Check distance every 500ms

// --- I2C LCD Configuration ---
// The I2C address will be found automatically, but we declare the LCD object here.
LiquidCrystal_I2C lcd(0x27, 16, 2); // Initialized with a common default address
bool lcdFound = false;

// --- I2C Scanner Function ---
// This function scans the I2C bus and returns the address of the first device it finds.
byte i2cScanner() {
  Serial.println("\nRunning I2C Scanner...");
  Serial.println("If no address is found, check your wiring!");

  byte error, address;
  byte foundAddress = 0;

  for (address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    error = Wire.endTransmission();
    
    if (error == 0) {
      Serial.print("I2C device found at address 0x");
      if (address < 16) {
        Serial.print("0");
      }
      Serial.println(address, HEX);
      foundAddress = address;
      break; // Stop scanning once a device is found
    }
  }

  if (foundAddress == 0) {
    Serial.println("No I2C devices found.\n");
  } else {
    Serial.println("LCD successfully initialized.");
  }
  
  return foundAddress;
}

// --- WiFi setup function ---
void initWiFi() {
  WiFi.begin(ssid, password);
  WiFi.setSleep(false); // Disable WiFi power-saving mode for a stable connection
  Serial.print("INFO: Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nINFO: Connected to WiFi. IP address:");
  Serial.println(WiFi.localIP());
}

// --- Distance measurement function for ultrasonic sensor ---
long readDistanceCM() {
  // Clears the TRIG_PIN condition
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  // Sets the TRIG_PIN HIGH (active) for 10 microseconds
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  // Reads the ECHO_PIN, returns the sound wave travel time in microseconds
  // Timeout of 30000 microseconds (30 ms) to prevent infinite waits
  long duration = pulseIn(ECHO_PIN, HIGH, 30000); 
  
  // Handle potential 0 duration (timeout or very close object)
  if (duration == 0) {
    return 0; // Return 0 if no pulse is detected within timeout
  }
  // Calculate the distance in CM
  // Speed of sound is 0.034 cm/microsecond. Divide by 2 for one-way travel.
  return duration * 0.034 / 2;
}

// --- Servo control logic function ---
void controlServo(String classification) {
  if (classification == "0") { // Biodegradable
    Serial.println("INFO: Received: Biodegradable. Moving servo to 90 degrees.");
    if (lcdFound) {
      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("Biodegradable!");
    }
    myServo.write(zeroPos); // Open for biodegradable
  } else if (classification == "1") { // Non-biodegradable
    Serial.println("INFO: Received: Non-biodegradable. Moving servo to 0 degrees.");
    if (lcdFound) {
      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("Non-Biodegradable!");
    }
    myServo.write(openPos); // Close for non-biodegradable (or initial position)
  } else {
    Serial.printf("WARNING: Received unknown classification: %s\n", classification.c_str());
  }
  delay(2000); // Keep servo in position for 2 seconds
  if (lcdFound) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Waiting...");
    lcd.setCursor(0, 1);
    // This line is added to prevent junk text from appearing after the servo moves.
    lcd.print("                ");
  }
  myServo.write(zeroPos); // Return servo to default/closed position after action
}

// --- WebSocket event handler ---
void webSocketEvent(WStype_t type, uint8_t * payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      Serial.println("INFO: WebSocket connected to server.");
      // Reset sensingPaused flag on successful reconnection
      sensingPaused = false;
      Serial.println("INFO: Sensing resumed due to WebSocket reconnection.");
      if (lcdFound) {
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Connected!");
        delay(1000);
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Waiting...");
      }
      break;
    case WStype_DISCONNECTED:
      Serial.println("INFO: WebSocket disconnected from server.");
      if (lcdFound) {
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Disconnected!");
      }
      break;
    case WStype_TEXT: { // Use curly braces to create a new scope for 'message'
      String message = String((char*)payload);
      Serial.printf("INFO: Received text from server: %s\n", message.c_str());
      
      if (message == "resume_sensing") {
        sensingPaused = false; // Resume sensing
        Serial.println("INFO: Received 'resume_sensing' from server. Resuming ultrasonic sensing.");
        if (lcdFound) {
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Resuming sense...");
          delay(1000);
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("Waiting...");
        }
      } else {
        // This should be the classification ("0" or "1")
        controlServo(message);
      }
      break;
    }
    case WStype_BIN:
      Serial.printf("WARNING: Received unexpected binary data of length %u.\n", length);
      break;
    case WStype_PING:
      Serial.println("DEBUG: Received PING from server.");
      break;
    case WStype_PONG:
      Serial.println("DEBUG: Received PONG from server.");
      break;
    case WStype_ERROR:
      Serial.printf("ERROR: WebSocket ERROR: %s\n", payload);
      break;
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println("INFO: Starting Node32s client...");

  // Initialize pins
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  myServo.attach(SERVO_PIN);
  myServo.write(zeroPos); // Set servo to initial position (closed)

  // Initialize the I2C bus and run the scanner
  Wire.begin(SDA_PIN, SCL_PIN);
  byte lcdAddress = i2cScanner();

  // If an address was found, initialize the LCD object with it
  if (lcdAddress != 0) {
    lcd = LiquidCrystal_I2C(lcdAddress, 16, 2);
    lcdFound = true;

    // Initialize the LCD screen and display a welcome message
    lcd.begin(); // FIX: Replaced init() with begin()
    lcd.backlight();
    lcd.setCursor(0, 0);
    lcd.print("RoboBin Ready");
    lcd.setCursor(0, 1);
    lcd.print("Connecting...");
  } else {
    Serial.println("WARNING: LCD not found. Cannot display messages.");
  }

  initWiFi(); // Connect to WiFi

  // --- OTA SETUP ---
  ArduinoOTA.setHostname("RoboBin");
  
  // Set a password for OTA updates for security
  ArduinoOTA.setPassword("password"); 

  // Handlers for OTA events
  ArduinoOTA
    .onStart([]() {
      String type;
      if (ArduinoOTA.getCommand() == U_FLASH) {
        type = "sketch";
      } else { // U_SPIFFS
        type = "filesystem";
      }
      // NOTE: if updating SPIFFS this would be the place to unmount SPIFFS using SPIFFS.end()
      Serial.println("OTA Start updating " + type);
      if (lcdFound) {
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("OTA Update...");
      }
    })
    .onEnd([]() {
      Serial.println("\nOTA End");
      if (lcdFound) {
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Update Complete!");
      }
    })
    .onProgress([](unsigned int progress, unsigned int total) {
      Serial.printf("Progress: %u%%\r", (progress / (total / 100)));
      if (lcdFound) {
        lcd.setCursor(0, 1);
        lcd.print("Progress: ");
        lcd.print(progress / (total / 100));
        lcd.print("%   ");
      }
    })
    .onError([](ota_error_t error) {
      Serial.printf("OTA Error[%u]: ", error);
      if (error == OTA_AUTH_ERROR) {
        Serial.println("Auth Failed");
      } else if (error == OTA_BEGIN_ERROR) {
        Serial.println("Begin Failed");
      } else if (error == OTA_CONNECT_ERROR) {
        Serial.println("Connect Failed");
      } else if (error == OTA_RECEIVE_ERROR) {
        Serial.println("Receive Failed");
      } else if (error == OTA_END_ERROR) {
        Serial.println("End Failed");
      }
      if (lcdFound) {
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("OTA Error!");
      }
    });

  ArduinoOTA.begin();
  
  // Initialize WebSocket client
  webSocket.begin(host, port, ws_path);
  webSocket.onEvent(webSocketEvent);
  webSocket.setReconnectInterval(5000); // Attempt to reconnect every 5 seconds

  // Enable heartbeats to keep the connection alive
  webSocket.enableHeartbeat(15000, 3000, 2); 
}

void loop() {
  // This must be called frequently to process WebSocket events and maintain connection
  webSocket.loop();
  
  // This is the key to making OTA work, it needs to be called in the loop
  ArduinoOTA.handle();

  // Only check distance if sensing is not paused
  if (!sensingPaused && millis() - lastDistanceCheckTime > DISTANCE_CHECK_INTERVAL_MS) {
    long distance = readDistanceCM();
    Serial.print("DEBUG: Distance: ");
    Serial.print(distance);
    Serial.println(" cm");
    
    // Display the current distance on the LCD
    if (lcdFound) {
      lcd.setCursor(0, 1);
      lcd.print("Dist: ");
      lcd.print(distance);
      lcd.print(" cm ");
    }

    // Check if an object is within the trigger distance (0 < distance <= 20cm)
    if (distance > 0 && distance <= TRIGGER_DISTANCE_CM) {
      if (!objectDetectedPreviously) {
        Serial.println("INFO: Object detected! Sending 'object_detected' to server.");
        if (webSocket.isConnected()) {
          webSocket.sendTXT("object_detected");
          objectDetectedPreviously = true; // Set flag to true to avoid repeated sends
          sensingPaused = true; // Pause sensing immediately after sending
          Serial.println("INFO: Ultrasonic sensing paused.");
          if (lcdFound) {
            lcd.clear();
            lcd.setCursor(0, 0);
            lcd.print("Object detected!");
            lcd.setCursor(0, 1);
            lcd.print("Scanning...");
          }
        } else {
          Serial.println("WARNING: WebSocket not connected. Cannot send object_detected.");
        }
      }
    } else {
      // Reset the flag if no object is detected (object moved away or out of range)
      objectDetectedPreviously = false;
    }
    lastDistanceCheckTime = millis();
  }
}
