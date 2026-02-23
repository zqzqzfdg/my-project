#include <Arduino.h>          // 引入 Arduino 核心库
#include <Wire.h>             // 引入 I2C 通信库（用于屏幕和传感器）
#include <Adafruit_GFX.h>     // 引入图形库（OLED 绘图基础）
#include <Adafruit_SSD1306.h> // 引入 OLED 屏幕驱动库
#include <DHT.h>              // 引入温湿度传感器库
#include <Adafruit_SGP30.h>   // 引入 SGP30 气体传感器库（CO2/TVOC）

#include <WiFi.h>         // 引入 ESP32 WiFi 库
#include <WebServer.h>    // 引入网页服务器库
#include <WiFiClient.h>   // 引入 WiFi 客户端库
#include <PubSubClient.h> // 引入 MQTT 协议库

// ========== 宏定义与引脚配置 ==========
#define DHTPIN 4         // DHT11 数据引脚 -> GPIO 4
#define DHTTYPE DHT11    // 传感器型号定义
#define SOIL_PIN 34      // 土壤湿度传感器（模拟量） -> GPIO 34
#define SCREEN_WIDTH 128 // OLED 宽度
#define SCREEN_HEIGHT 64 // OLED 高度
#define OLED_ADDR 0x3C   // OLED I2C 地址

// ========== WiFi 网络配置 ==========
//  2.4GHz
const char *ssid = "CMCC-x4vx";
const char *password = "xfpau43m";

// ========== 硬件对象实例化 ==========
DHT dht(DHTPIN, DHTTYPE);                                         // 创建 DHT 对象
Adafruit_SGP30 sgp;                                               // 创建 SGP30 对象
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1); // 创建 OLED 对象
WebServer server(80);                                             // 创建网页服务器，监听 80 端口

// ========== MQTT 服务器配置 ==========
const char *mqtt_server = "117.72.118.65"; // MQTT 服务器 IP
const int mqtt_port = 1883;                // MQTT 端口（默认 1883）
WiFiClient espWiFiClient;                  // 创建网络客户端
PubSubClient mqttClient(espWiFiClient);    // 创建 MQTT 客户端

const char *mqtt_user = ""; // MQTT 用户名（如果没有留空）
const char *mqtt_pass = ""; // MQTT 密码（如果没有留空）

const char *pubTopic = "mushroom/esp32/data"; // 发布主题：发送传感器数据
const char *subTopic = "mushroom/esp32/cmd";  // 订阅主题：接收远程命令

// ========== 全局变量（用于数据共享） ==========
float g_t = 0.0, g_h = 0.0, g_soil = 0.0; // 存放 温度、湿度、土壤湿度
uint16_t g_eCO2 = 0, g_TVOC = 0;          // 存放 CO2、TVOC
int g_light = 0;                          // 光照（预留）

// ========== 时间管理变量（替代 delay） ==========
unsigned long lastSensorRead = 0;              // 上次读取传感器的时间点
unsigned long lastWiFiCheck = 0;               // 上次检查 WiFi 的时间点
const unsigned long sensorInterval = 2000;     // 传感器读取间隔：2000毫秒（2秒）
const unsigned long wifiCheckInterval = 10000; // WiFi 检查间隔：10000毫秒（10秒）

// ========== 函数定义区 ==========

// [MQTT 回调函数] 当收到订阅主题的消息时，会触发这里
void mqttCallback(char *topic, byte *payload, unsigned int length)
{
  String msg;
  // 将收到的字节流转换为字符串
  for (unsigned int i = 0; i < length; i++)
    msg += (char)payload[i];
  Serial.printf("MQTT 收到 [%s] : %s\n", topic, msg.c_str());
  // 可以在这里添加控制逻辑，比如收到 "OPEN" 就打开水泵
}

// [MQTT 重连函数] 处理断线重连逻辑
void mqttReconnect()
{
  if (mqttClient.connected())
    return; // 如果已经连接，直接返回

  Serial.println("尝试连接 MQTT...");
  bool connected = false;

  // 根据是否有用户名密码选择不同的连接方式
  if (strlen(mqtt_user) > 0)
  {
    connected = mqttClient.connect("esp32-client", mqtt_user, mqtt_pass);
  }
  else
  {
    connected = mqttClient.connect("esp32-client");
  }

  if (connected)
  {
    Serial.println("MQTT 已连接");
    mqttClient.subscribe(subTopic); // 连接成功后，重新订阅主题
  }
  else
  {
    Serial.printf("MQTT 连接失败，状态码：%d\n", mqttClient.state());
  }
}

// [网页处理函数] 当访问 IP 根目录时生成的 HTML 页面
void handleRoot()
{
  // HTML 头：设置编码为 UTF-8，并设置每 2 秒自动刷新一次页面
  String html = "<html><head><meta charset='UTF-8'><meta http-equiv='refresh' content='2'>";
  html += "<title>物联网监控系统</title></head><body>";
  html += "<h1>智能环境监控站</h1>";
  // 将全局变量中的最新数据嵌入到 HTML 中
  html += "<p>温度: " + String(g_t, 1) + " ℃</p>";
  html += "<p>湿度: " + String(g_h, 1) + " %</p>";
  html += "<p>土壤湿度: " + String(g_soil, 1) + " %</p>";
  html += "<p>光照值: " + String(g_light, 0) + "</p>";
  html += "<p>CO2浓度: " + String(g_eCO2) + " ppm</p>";
  html += "<p>TVOC: " + String(g_TVOC) + " ppb</p>";
  html += "</body></html>";
  server.send(200, "text/html", html); // 发送响应给浏览器
}

// 提供给微信小程序/前端的 JSON 数据接口
void handleApiData()
{
  String json = "{";
  json += "\"t\":" + String(g_t, 1) + ",";
  json += "\"h\":" + String(g_h, 1) + ",";
  json += "\"soil\":" + String(g_soil, 1) + ",";
  json += "\"co2\":" + String(g_eCO2) + ",";
  json += "\"tvoc\":" + String(g_TVOC);
  json += "}";

  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", json);
}

// 处理 CORS 预检请求，便于小程序/浏览器访问
void handleOptions()
{
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET,OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  server.send(204);
}

// [土壤湿度读取函数] 将模拟值转换为百分比
float readSoil()
{
  int value = analogRead(SOIL_PIN); // 读取 ADC 值 (0-4095)
  // map 映射：假设 3000 是干燥（0%），1300 是在水中（100%）
  // 注意：如果数值反了，交换 3000 和 1300 的位置
  float percent = map(value, 3000, 1300, 0, 100);
  percent = constrain(percent, 0, 100); // 限制结果在 0-100 之间
  return percent;
}

// ========== 初始化 setup() ==========
void setup()
{
  Serial.begin(115200); // 开启串口调试
  Wire.begin(21, 22);   // 开启 I2C 总线 (SDA=21, SCL=22)
  dht.begin();          // 开启温湿度传感器

  // 初始化 SGP30
  if (!sgp.begin())
  {
    Serial.println("未找到 SGP30 传感器");
  }
  else
  {
    Serial.println("SGP30 初始化成功");
    // sgp.setIAQBaseline(0x8E68, 0x8F6E); // 如果有校准过的基线数据，可以在此设置
  }

  // 初始化 OLED
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR))
  {
    Serial.println("OLED 初始化失败");
    while (1)
      ; // 如果屏幕坏了，死循环停机
  }
  display.clearDisplay(); // 清屏

  // 连接 WiFi
  Serial.println("\n[WiFi] 正在连接: " + String(ssid));
  WiFi.begin(ssid, password);

  // 等待 WiFi 连接（超时机制）
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20)
  {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println("\n[WiFi] 连接成功！IP: " + WiFi.localIP().toString());
  }
  else
  {
    Serial.println("\n[WiFi] 连接超时");
  }

  // 启动网页服务器
  server.on("/", handleRoot);
  server.on("/api/data", HTTP_GET, handleApiData); // 微信小程序面向小程序/前端的 JSON 数据接口并开放 CORS
  server.on("/api/data", HTTP_OPTIONS, handleOptions);
  server.begin();
  Serial.println("HTTP 服务器已启动");

  // 设置 MQTT 服务器
  mqttClient.setServer(mqtt_server, mqtt_port);
  mqttClient.setCallback(mqttCallback);

  if (WiFi.status() == WL_CONNECTED)
  {
    mqttReconnect(); // 如果有网，尝试连接 MQTT
  }

  // 记录系统启动时间
  lastSensorRead = millis();
  lastWiFiCheck = millis();
}

// ========== 主循环 loop() ==========
void loop()
{
  // 1. 处理网页请求（必须频繁调用）
  server.handleClient();

  // 2. 检查 WiFi 连接保活（非阻塞，每 10 秒查一次）
  if (millis() - lastWiFiCheck >= wifiCheckInterval)
  {
    if (WiFi.status() != WL_CONNECTED)
    {
      Serial.println("WiFi 断开，正在重连...");
      WiFi.reconnect();
    }
    lastWiFiCheck = millis(); // 更新检查时间
  }

  // 3. 处理 MQTT 任务（连接保持与消息接收）
  if (WiFi.status() == WL_CONNECTED)
  {
    if (!mqttClient.connected())
    {
      mqttReconnect();
    }
    mqttClient.loop(); // 保持心跳，处理收发
  }

  // 4. 定时读取传感器与发布数据（非阻塞，每 2 秒一次）
  // 核心逻辑：当前时间 - 上次时间 >= 间隔
  if (millis() - lastSensorRead >= sensorInterval)
  {
    // --- 读取数据 ---
    float t = dht.readTemperature();
    float h = dht.readHumidity();

    // 简单的数据校验：如果是 NaN (Not a Number) 则说明读取失败
    if (!isnan(t) && !isnan(h))
    {
      g_t = t;
      g_h = h;
    }

    g_soil = readSoil(); // 读取土壤

    if (sgp.IAQmeasure())
    { // 读取空气质量
      g_eCO2 = sgp.eCO2;
      g_TVOC = sgp.TVOC;
    }

    // --- 发布 MQTT 数据 ---
    if (mqttClient.connected())
    {
      // 准备 JSON 格式的数据包
      char mqtt_payload[256];
      // snprintf 安全地将变量填入字符串格式中
      snprintf(mqtt_payload, sizeof(mqtt_payload),
               "{\"t\":%.1f,\"h\":%.1f,\"soil\":%.1f,\"co2\":%d,\"tvoc\":%d}",
               g_t, g_h, g_soil, g_eCO2, g_TVOC);

      // 发送主题和内容
      mqttClient.publish(pubTopic, mqtt_payload);
    }

    // --- 串口打印调试 ---
    Serial.printf("T:%.1fC H:%.1f%% Soil:%.1f%% CO2:%d TVOC:%d\n",
                  g_t, g_h, g_soil, g_eCO2, g_TVOC);

    // --- OLED 显示更新 ---
    display.clearDisplay();
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.printf("Temp: %.1f C\n", g_t);
    display.printf("Hum : %.1f %%\n", g_h);
    display.printf("Soil: %.1f %%\n", g_soil);
    display.printf("CO2 : %d ppm\n", g_eCO2);
    display.printf("TVOC: %d ppb\n", g_TVOC);
    display.display();

    // 更新时间戳，准备下一个周期
    lastSensorRead = millis();
  }

  yield(); // 让出 CPU 资源，防止看门狗复位
}