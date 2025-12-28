/*

    Arduino LCD Wifi Weather Display

    This sketch was tested on the Arduino Uno R4 Wifi with an Adafruit TFT 
    ST7735 Shield with SD card reader. It downloads the weather data from
    the National Weather Service and displays temperatures and current 
    conditions image on the TFT.

    The weather icons must be downloaded from the NWS website converted to
    bitmap and saved to an SD card in the "/weather" directory. This page has
    some but not all of the files. https://www.weather.gov/forecast-icons/

    It relies on the Arduino Weather Data Downloader library from here:
    https://github.com/DTSavaria/ArduinoWeatherDataDownloader

    Copyright (c) 2025 Daniel Savaria
    https://github.com/DTSavaria
*/

#include <WiFiS3.h>
#include <ArduinoWeatherDataDownloader.hpp>
#include <Adafruit_ST7735.h>
#include <SdFat_Adafruit_Fork.h>
#include <Adafruit_SPIFlash.h>
#include <Adafruit_ImageReader.h>


////// vv CUSTOMIZE OPTIONS vv //////

// 1.  Open this file and set your wifi network name and password
#include "arduino_secrets.h"
const String WIFI_SSID = SECRET_SSID;
const String WIFI_PASS = SECRET_PASS;

/*
    2. Set the your location as latitude and longitude. You can look it up on
    a map. Use decimal degrees. Don't use minutes and seconds. Don't use
    N/S/E/W. Instead N and W should be positive and S and E should be negative.
*/
const String LAT = "41.8292";
const String LON = "-71.4132";


// 3. set to true for celsius, or false for fahrenheit
const bool SHOW_CELSIUS = false;
const TemperatureUnit OUT = (SHOW_CELSIUS)
                              ? TemperatureUnit::CELSIUS
                              : TemperatureUnit::FAHRENHEIT;
const String UNITS = (SHOW_CELSIUS) ? " C" : " F";

/*
    4. adjust up or down to refresh the data less or more often length in
    milliseconds between data download
    5 * 60 * 1000 is 5 minutes
    2 * 1000 is 2 seconds
*/
const unsigned long DOWNLOAD_INTERVAL = 5 * 60 * 1000;
const unsigned long INDOOR_INTERVAL = 2 * 1000;

/*
    5. The colors used can be changed here. Keep in mind that most weather
    icons displayed have a lot of blue, black, or white, so pick a
    background color that can look good next to any. The color format 
    used is RGB565.
*/
const uint16_t BACKGROUND_COLOR = 0x76b2;
const uint16_t TEXT_COLOR = 0x0000;
const uint16_t ALERT_COLOR = 0xb080;

/*
    6. Screen rotation. This value can be 1 or 3. If the display is upside
    down, try the other value.
*/
const uint8_t ROTATION = 3;

/*
    6. Modulino
    If you have a Thermo Modulino and plug it in, its reading will be displayed
    as the indoor temperature. Everything will still work even if it's not
    connected, but if you're not using it and don't want to download the
    Modulino library, just comment out the following line
*/
#define COMPILE_MODULINO
#ifdef COMPILE_MODULINO
#include <Modulino.h>
ModulinoThermo thermo;
#else
bool thermo = false;
#endif

////// ^^ CUSTOMIZE OPTIONS ^^ //////

const int16_t BORDER_WIDTH = 3;
const int16_t IMAGE_WIDTH = 86;
const int16_t IMAGE_HEIGHT = 86;

// directory of the weather images on the SD card with trailing slash
const String WEATHER_DIR = "/weather/";

// Refer to the AdaFruit examples for more information on these values
#define SD_CS 4
#define TFT_CS 10
#define TFT_DC 8
#define TFT_RST -1

// you might be able to swap in a different adafruit display here, not tested though
Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_DC, TFT_RST);

// used to connect and download data with WiFi
WiFiSSLClient wifi;

// used to download weather data from the National Weather Service
NwsWeatherData *weatherData;

SdFat SD;  // SD card filesystem
Adafruit_ImageReader reader(SD);

int previousIn = 9999;
String previousImage = "";

uint16_t messageCharWidth = 0;
uint16_t messageCharHeight = 0;
size_t charCountMax = 0;

struct MessageInfo {
  String previousMessage = "";
  size_t messageStart = 0;
  int16_t pixelStart = 0;
  bool scrollMessage = false;
  int16_t y = 0;
  uint16_t textColor = TEXT_COLOR;
};

MessageInfo messageInfo{};
MessageInfo alertInfo{};

unsigned long lastIndoorRefresh = 0;
bool downloadSinceLastRefresh = false;

/*
    The setup section to prepare the application.
*/
void setup() {
  Serial.begin(9600);  //serial connection for debug messages

  // prepare screen
  tft.initR(INITR_BLACKTAB);
  tft.cp437(true);
  tft.setRotation(ROTATION);
  tft.fillScreen(BACKGROUND_COLOR);
  tft.setTextWrap(false);

  // prepare sd card
  if (!SD.begin(SD_CS)) {
    showTftError("Couldn't initialize SD card", true);
  }

  delay(100);
  Serial.println();
  Serial.println("Starting");

  // print the settings to the serial connection
  Serial.println("Settings:");
  Serial.println("  Location: (" + LAT + ", " + LON + ")");
  Serial.print("  Wifi Network: ");
  Serial.println(SECRET_SSID);
  Serial.println("  Units: " + UNITS);
  Serial.print("  Time between data download refresh (ms): ");
  Serial.println(DOWNLOAD_INTERVAL);
  Serial.print("  Time between indoor temp refresh (ms): ");
  Serial.println(INDOOR_INTERVAL);

//initialize the Modulino Thermo
#ifdef COMPILE_MODULINO
  Modulino.begin();
  if (!thermo.begin()) {
    Serial.println("Modulino Thermo not found");
  }
#endif

  // figure out some display stuff
  tft.setTextSize(2);
  int16_t x, y;
  tft.getTextBounds(" ", 0, 0, &x, &y, &messageCharWidth,
                    &messageCharHeight);
  charCountMax = tft.width() / messageCharWidth;

  messageInfo.y = BORDER_WIDTH + IMAGE_HEIGHT + BORDER_WIDTH;
  alertInfo.textColor = ALERT_COLOR;

  // connect to wifi and download weather data
  connectToWifi();
  weatherData = new NwsWeatherData(wifi, LAT, LON);
  downloadData();
}

/*
    The loop. Download forecast if it is time to.
    Then update the display if needed.
*/
void loop() {
  unsigned long currentTime = millis();

  if (currentTime - weatherData->getLastDownloadTime()
      > DOWNLOAD_INTERVAL) {
    downloadData();  // download forecast
  }

  updateDisplay(currentTime); // refresh the screen
}

/*
    Download the forecast from the Internet.
*/
void downloadData() {
  Serial.println("Downloading new data");

  weatherData->downloadNewData();

  // check if it downloaded okay
  if (!weatherData->hasValidData()) {
    showTftError("ERROR Could not download weather data.\nPress reset", true);
  }
  downloadSinceLastRefresh = true;
}

/*
    Check the indoor temp. Update the temperature displays and graphic
    if needed. Display the weather description and alert or scroll them if
    needed.
*/
void updateDisplay(unsigned long currentTime) {
  int indoor;
  boolean indoorRefresh = false;

  // get indoor temp
  if (currentTime - lastIndoorRefresh > INDOOR_INTERVAL) {
    if (thermo) {
#ifdef COMPILE_MODULINO
      indoor = round(NwsWeatherData::convertTemperature(
        thermo.getTemperature(), TemperatureUnit::CELSIUS, OUT));
      indoorRefresh = previousIn != indoor;
#endif
    } else {
      indoor = previousIn;
    }
    lastIndoorRefresh = currentTime;
  } else {
    indoor = previousIn;
  }

  // refresh temperatures on display
  if (indoorRefresh || downloadSinceLastRefresh) {
    // when it is night time, a high temperature is not provided by the api
    double hD = weatherData->getTodaysHighTemperature(OUT);
    int high;
    bool useHigh = !isnan(hD);
    if (useHigh) {
      high = round(hD);
    }
    int outdoor = round(weatherData->getStationTemperature(OUT));
    printTemperature(indoor, thermo, outdoor);

    int low = round(weatherData->getTonightsLowTemperature(OUT));
    printHighLow(high, useHigh, low);

    previousIn = indoor;
  }

  // update the wether image on display
  if (downloadSinceLastRefresh) {
    String image = weatherData->getWeatherImageFileName();

    if (!image.equals(previousImage)) {
      updateWeatherImage(image);
      previousImage = image;
    }
  }

  // display/scroll current weather conditions
  if (downloadSinceLastRefresh) {
    String message = weatherData->getCurrentPeriodName() + ": "
                     + weatherData->getCurrentPeriodWeather();
    messageInfo.scrollMessage = needsScroll(message);

    if (messageInfo.scrollMessage) {
      message = "   " + message;
    }
    printMessage(message, messageInfo);
  } else {
    printMessage(messageInfo.previousMessage, messageInfo);
  }

  // display / scroll hazard alerts, need to concat if multiple hazards
  if (downloadSinceLastRefresh) {
    String hazard;
    size_t hazardCount = weatherData->getHazardCount();
    for (size_t index = 0; index < hazardCount; index++) {
      if (index != 0) {
        hazard.concat("   ");
      }
      hazard.concat(weatherData->getHazard(index));
    }

    alertInfo.scrollMessage = needsScroll(hazard);

    if (alertInfo.scrollMessage) {
      hazard = "   " + hazard;
    }
    alertInfo.y = tft.getCursorY();
    printMessage(hazard, alertInfo);
  } else {
    printMessage(alertInfo.previousMessage, alertInfo);
  }

  downloadSinceLastRefresh = false;
}

/*
    Display the indoor and outdoor temperature in larger font
    on the top of the screen.
*/
void printTemperature(int indoor, bool useIndoor, int outdoor) {
  tft.setTextColor(TEXT_COLOR, BACKGROUND_COLOR);
  tft.setCursor(BORDER_WIDTH, BORDER_WIDTH);

  String outPrefix = "";

  if (useIndoor) {
    printBigString(indoor, "In :");
    tft.setCursor(BORDER_WIDTH, tft.getCursorY());
    outPrefix = "Out:";
  }

  printBigString(outdoor, outPrefix);
}

/*
    Format and display a large font temperature string.
*/
void printBigString(int temperature, const String &prefix) {
  String tempString = String(temperature);
  while (tempString.length() < 2) {
    tempString = " " + tempString;
  }

  if (prefix.isEmpty()) {
    tempString = " " + tempString;
  } else {
    tft.setTextSize(1);
    tft.print(prefix);
  }

  tft.setTextSize(2);
  tft.print(tempString);

  if (tempString.length() < 3 || prefix.isEmpty()) {
    tft.write(0xF8);
  }
  tft.println();
}

/*
    Display the high and low forecast in smaller font below the indoor and 
    outdoor temperatures
*/
void printHighLow(int high, bool useHigh, double low) {
  // if it's daytime, print today's high temperature
  tft.setTextSize(1);
  tft.setTextColor(TEXT_COLOR, BACKGROUND_COLOR);
  tft.setCursor(BORDER_WIDTH, tft.getCursorY());
  tft.print(formatSmallString(high, useHigh, "H"));

  // print tonight's low temperature
  tft.print(' ');
  tft.print(formatSmallString(low, true, "L"));
}

/*
    Format and return a small font temperature string
*/
String formatSmallString(int temperature, bool valid, const String &id) {
  String tempString;
  if (valid) {
    tempString = String(temperature);
  } else {
    tempString = String("--");
  }

  while (tempString.length() < 2) {
    tempString = " " + tempString;
  }

  if (tempString.length() < 3) {
    tempString = id + ":" + tempString;
  } else {
    tempString = id + tempString;
  }

  return tempString;
}

/*
    Take the png image path returned by the weather api and load the bitmap 
    version of it from the SD card to display in the top right corner
*/
void updateWeatherImage(const String &image) {
  String img = image;

  img.replace(".png", ".bmp");
  img = String(WEATHER_DIR + img);

  ImageReturnCode stat = reader.drawBMP(
    img.c_str(), tft,
    tft.width() - IMAGE_WIDTH - BORDER_WIDTH,
    BORDER_WIDTH);

  switch (stat) {
    case IMAGE_SUCCESS:
      break;
    case IMAGE_ERR_FILE_NOT_FOUND:
      {
        String m("File not found:\n");
        m.concat(img);
        showTftError(m, true);
      }
      break;
    case IMAGE_ERR_FORMAT:
      {
        String m("Image format error: ");
        m.concat(img);
        showTftError(m, true);
      }
      break;
    case IMAGE_ERR_MALLOC:
      {
        String m("Memory allocation error: ");
        m.concat(img);
        showTftError(m, true);
      }
      break;
  }
}

/*
    Print the weather condition or hazard message. Scroll the message if it is
    too long to display the entire message at once. Calling this repeatedly in
    a loop with the same message will cause it to scroll.
*/
void printMessage(const String &message, MessageInfo &info) {

  tft.setTextSize(2);
  tft.setCursor(0, info.y);

  // if the message hasn't changed and it doesn't need to be scrolled,
  // there is nothing to do.
  bool isNew = !message.equals(info.previousMessage);
  if (!isNew && !info.scrollMessage) {
    tft.println();
    return;
  }

  info.previousMessage = message;

  // if it is new, do a few calculations and clear out the message area
  if (isNew) {
    info.messageStart = 0;
    info.pixelStart = 0;
    tft.fillRect(0, tft.getCursorY(), tft.width(),
                 messageCharHeight, BACKGROUND_COLOR);
  }

  // If the whole message can't be displayed at once, get a substring of the
  // message to show. This
  String toShow = message;
  if (info.scrollMessage) {
    toShow = message.substring(
      info.messageStart, info.messageStart + charCountMax + 2);
  } else {
    info.pixelStart = BORDER_WIDTH;
  }

  // display the message on the screen
  tft.setCursor(info.pixelStart, tft.getCursorY());
  tft.setTextSize(2);
  tft.setTextColor(info.textColor, BACKGROUND_COLOR);
  tft.println(toShow);

  // calculate the scroll for the next time this is called.
  // first move the message a number of pixels to the left, when this has
  // happened enough times that an entire character has scrolled offscreen,
  // then reset the pixel offset and increase the character offset
  if (info.scrollMessage) {
    int pixelScroll = 1;
    for (int i = 0; i < pixelScroll; i++) {
      if (--info.pixelStart % messageCharWidth == 0) {
        info.pixelStart = 0;
        if (++info.messageStart >= message.length() - charCountMax / 2) {
          info.messageStart = 0;
        }
      }
    }
  }
}

boolean needsScroll(const String &message) {
  return message.length() > charCountMax;
}

/*
    Connect to the wifi and display a message if it failed.
*/
void connectToWifi() {
  // check for the WiFi module:
  if (WiFi.status() == WL_NO_MODULE) {
    // don't continue
    showTftError("Communication with WiFi module failed!", true);
  }

  String fv = WiFi.firmwareVersion();
  if (fv < WIFI_FIRMWARE_LATEST_VERSION) {
    showTftError("Please upgrade the WiFi firmware", false);
  }

  int status = WL_IDLE_STATUS;
  while (status != WL_CONNECTED) {
    Serial.println("Attempting to connect to: " + WIFI_SSID);

    status = WiFi.begin(WIFI_SSID.c_str(), WIFI_PASS.c_str());
    Serial.print("Status code: ");
    Serial.println(status);

    if (status == WL_CONNECT_FAILED) {
      showTftError("WiFi connection failed. Check SSID/password", true);
    }

    if (WiFi.localIP() == "0.0.0.0") {
      status = WL_IDLE_STATUS;
    }
  }

  // everything worked, print the status to Serial

  Serial.print("Connected to: ");
  Serial.println(WiFi.SSID());

  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());
}

void showTftError(const String &message, const boolean forever) {
  Serial.println(message);
  tft.fillScreen(BACKGROUND_COLOR);
  tft.setTextSize(1);
  tft.setTextColor(TEXT_COLOR);
  tft.setCursor(1, 1);
  tft.println(message);

  while (forever) {
    ;
  }
}
