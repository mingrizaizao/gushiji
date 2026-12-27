
#include <SoftwareSerial.h>
#include <EEPROM.h>

// =====================================================
// MP3-TF-16P 串口
// SoftwareSerial(接收脚, 发送脚)
// =====================================================
SoftwareSerial mp3Serial(10, 11);

// =====================================================
// 按键引脚
// 按键另一端全部接 GND
// =====================================================
#define KEY_VOLUME_UP       2
#define KEY_PREV_EPISODE    3
#define KEY_VOLUME_DOWN     4
#define KEY_NEXT_STORY      5
#define KEY_NEXT_EPISODE    6
#define KEY_PREV_STORY      7

// =====================================================
// 参数
// =====================================================
#define MAX_STORIES 99

#define EEPROM_MAGIC_ADDR   0
#define EEPROM_STORY_ADDR   1
#define EEPROM_EPISODE_ADDR 2
#define EEPROM_VOLUME_ADDR  3
#define EEPROM_MAGIC_VALUE  0xA5

// =====================================================
// 故事数据
// =====================================================
uint8_t storyCount = 0;

uint8_t storyFolders[MAX_STORIES];
uint8_t episodeCounts[MAX_STORIES];

uint8_t currentStory = 1;
uint8_t currentEpisode = 1;
uint8_t currentVolume = 20;

// =====================================================
// 按键消抖
// =====================================================
struct Button {
  uint8_t pin;
  bool lastReading;
  bool stableState;
  unsigned long lastChangeTime;
};

Button buttons[6] = {
  {KEY_PREV_STORY, HIGH, HIGH, 0},
  {KEY_NEXT_STORY, HIGH, HIGH, 0},
  {KEY_PREV_EPISODE, HIGH, HIGH, 0},
  {KEY_NEXT_EPISODE, HIGH, HIGH, 0},
  {KEY_VOLUME_UP, HIGH, HIGH, 0},
  {KEY_VOLUME_DOWN, HIGH, HIGH, 0}
};

bool buttonPressed(Button &btn) {

  bool reading = digitalRead(btn.pin);

  if (reading != btn.lastReading) {
    btn.lastChangeTime = millis();
    btn.lastReading = reading;
  }

  if (millis() - btn.lastChangeTime > 30) {

    if (reading != btn.stableState) {

      btn.stableState = reading;

      if (btn.stableState == LOW) {
        return true;
      }
    }
  }

  return false;
}

// =====================================================
// MP3-TF-16P 发送指令
// =====================================================
void sendMp3Command(uint8_t command,
                    uint8_t feedback,
                    uint16_t data) {

  uint8_t buffer[10];

  buffer[0] = 0x7E;
  buffer[1] = 0xFF;
  buffer[2] = 0x06;
  buffer[3] = command;
  buffer[4] = feedback;
  buffer[5] = (data >> 8) & 0xFF;
  buffer[6] = data & 0xFF;

  uint16_t checksum = 0 -
    (buffer[1] + buffer[2] + buffer[3] +
     buffer[4] + buffer[5] + buffer[6]);

  buffer[7] = (checksum >> 8) & 0xFF;
  buffer[8] = checksum & 0xFF;
  buffer[9] = 0xEF;

  for (uint8_t i = 0; i < 10; i++) {
    mp3Serial.write(buffer[i]);
  }
}

// =====================================================
// 接收 MP3 返回帧
// 自动跳过 ACK (0x41)
// 只返回真正需要的查询结果
// =====================================================
bool readMp3Response(uint8_t expectedCommand,
                     uint16_t &result,
                     unsigned long timeout = 1500) {

  uint8_t buffer[10];
  uint8_t index = 0;

  unsigned long startTime = millis();

  while (millis() - startTime < timeout) {

    if (!mp3Serial.available()) {
      continue;
    }

    uint8_t data = mp3Serial.read();

    // 寻找帧头
    if (index == 0) {
      if (data != 0x7E) {
        continue;
      }
    }

    buffer[index++] = data;

    if (index == 10) {

      index = 0;

      // 检查帧头、版本、长度和帧尾
      if (buffer[0] != 0x7E ||
          buffer[1] != 0xFF ||
          buffer[2] != 0x06 ||
          buffer[9] != 0xEF) {
        continue;
      }

      // 校验和
      uint16_t checksum = 0 -
        (buffer[1] + buffer[2] + buffer[3] +
         buffer[4] + buffer[5] + buffer[6]);

      uint16_t receivedChecksum =
        ((uint16_t)buffer[7] << 8) | buffer[8];

      if (checksum != receivedChecksum) {
        continue;
      }

      // 忽略 ACK
      if (buffer[3] == 0x41) {
        continue;
      }

      // 找到对应命令的查询结果
      if (buffer[3] == expectedCommand) {

        result =
          ((uint16_t)buffer[5] << 8) | buffer[6];

        return true;
      }
    }
  }

  return false;
}

// =====================================================
// 查询 TF 卡中的 MP3 文件总数
// CMD 0x48
// =====================================================
bool queryTotalFileCount(uint16_t &count) {

  uint16_t result = 0;

  // 清除上一次命令可能残留的接收数据
  while (mp3Serial.available()) {
    mp3Serial.read();
  }

  // 0x48：查询 TF 卡总文件数
  sendMp3Command(0x48, 0, 0);

  if (readMp3Response(0x48, result, 2000)) {

    count = result;
    return true;
  }

  count = 0;
  return false;
}

// =====================================================
// 查询指定文件夹的曲目数量
// CMD 0x4E
// =====================================================
bool queryEpisodeCount(uint8_t story,
                       uint8_t &count) {

  uint16_t result = 0;

  // 清除上一次查询可能残留的数据
  while (mp3Serial.available()) {
    mp3Serial.read();
  }

  // 使用 Feedback = 1
  sendMp3Command(0x4E, 1, story);

  bool received = readMp3Response(0x4E, result, 1500);

  // 扫描阶段停止模块播放
  sendMp3Command(0x16, 0, 0);
  delay(120);

  if (!received) {
    count = 0;
    return false;
  }

  if (result > 255) {
    result = 255;
  }

  count = (uint8_t)result;

  return true;
}

// =====================================================
// 查找故事在数组中的位置
// =====================================================
int8_t findStoryIndex(uint8_t folder) {

  for (uint8_t i = 0; i < storyCount; i++) {

    if (storyFolders[i] == folder) {
      return i;
    }
  }

  return -1;
}

// =====================================================
// 自动扫描所有故事
//
// 1. 使用 0x48 查询 TF 卡 MP3 文件总数
// 2. 从 01 文件夹开始查询 0x4E
// 3. 累计曲目数量
// 4. 达到总文件数后停止
// 5. 不使用 0x4F
// =====================================================
void scanStories() {

  Serial.println();
  Serial.println("开始扫描 TF 卡...");

  storyCount = 0;

  for (uint8_t i = 0; i < MAX_STORIES; i++) {
    storyFolders[i] = 0;
    episodeCounts[i] = 0;
  }

  uint16_t totalFileCount = 0;

  Serial.println("使用 0x48 查询 TF 卡 MP3 文件总数...");

  if (!queryTotalFileCount(totalFileCount)) {

    Serial.println("0x48 查询总文件数失败！");
    Serial.println("为避免查询不存在的文件夹，本次停止扫描。");

    Serial.println("--------------------------");
    Serial.println("扫描完成，实际故事数量：0");
    Serial.println("--------------------------");

    return;
  }

  Serial.print("TF 卡 MP3 文件总数：");
  Serial.println(totalFileCount);

  if (totalFileCount == 0) {

    Serial.println("TF 卡中没有 MP3 文件。");

    Serial.println("--------------------------");
    Serial.println("扫描完成，实际故事数量：0");
    Serial.println("--------------------------");

    return;
  }

  uint16_t scannedFileCount = 0;

  for (uint8_t folder = 1;
       folder <= MAX_STORIES &&
       scannedFileCount < totalFileCount;
       folder++) {

    uint8_t count = 0;

    Serial.print("正在查询文件夹：");

    if (folder < 10) Serial.print("0");

    Serial.println(folder);

    if (!queryEpisodeCount(folder, count)) {

      Serial.print("文件夹 ");

      if (folder < 10) Serial.print("0");

      Serial.print(folder);

      Serial.println(" 查询失败，停止扫描。");

      break;
    }

    if (count == 0) {

      Serial.print("文件夹 ");

      if (folder < 10) Serial.print("0");

      Serial.print(folder);

      Serial.println(" 返回曲目数为 0，停止扫描。");

      break;
    }

    // 保存故事文件夹编号和曲目数量
    storyFolders[storyCount] = folder;
    episodeCounts[storyCount] = count;

    storyCount++;

    // 累计文件数量
    scannedFileCount += count;

    Serial.print("发现故事文件夹 ");

    if (folder < 10) Serial.print("0");

    Serial.print(folder);

    Serial.print("，曲目数量：");
    Serial.println(count);

    Serial.print("累计已扫描文件数：");
    Serial.print(scannedFileCount);
    Serial.print(" / ");
    Serial.println(totalFileCount);

    // 达到总文件数，立即停止
    if (scannedFileCount >= totalFileCount) {

      Serial.println("累计文件数已达到 TF 卡总文件数，停止扫描。");

      break;
    }

    delay(100);
  }

  Serial.println("--------------------------");

  Serial.print("扫描完成，实际故事数量：");
  Serial.println(storyCount);

  Serial.print("已扫描曲目总数：");
  Serial.println(scannedFileCount);

  Serial.println("--------------------------");
}

// =====================================================
// EEPROM 保存设置
// =====================================================
void saveSettings() {

  EEPROM.update(EEPROM_MAGIC_ADDR,
                EEPROM_MAGIC_VALUE);

  EEPROM.update(EEPROM_STORY_ADDR,
                currentStory);

  EEPROM.update(EEPROM_EPISODE_ADDR,
                currentEpisode);

  EEPROM.update(EEPROM_VOLUME_ADDR,
                currentVolume);

  Serial.println("设置已保存");
}

// =====================================================
// EEPROM 读取设置
// =====================================================
void loadSettings() {

  if (EEPROM.read(EEPROM_MAGIC_ADDR) !=
      EEPROM_MAGIC_VALUE) {

    currentStory = 1;
    currentEpisode = 1;
    currentVolume = 20;

    saveSettings();

    return;
  }

  currentStory = EEPROM.read(EEPROM_STORY_ADDR);
  currentEpisode = EEPROM.read(EEPROM_EPISODE_ADDR);
  currentVolume = EEPROM.read(EEPROM_VOLUME_ADDR);

  if (currentVolume > 30) {
    currentVolume = 20;
  }

  if (storyCount == 0) {

    currentStory = 1;
    currentEpisode = 1;

    return;
  }

  // 检查上次保存的故事是否仍然存在
  int8_t index = findStoryIndex(currentStory);

  if (index < 0) {

    currentStory = storyFolders[0];
    currentEpisode = 1;

    return;
  }

  uint8_t count = episodeCounts[index];

  if (count == 0 ||
      currentEpisode < 1 ||
      currentEpisode > count) {

    currentEpisode = 1;
  }
}

// =====================================================
// 播放当前故事和曲目
// CMD 0x0F
// 高字节：文件夹
// 低字节：曲目
// =====================================================
void playEpisode() {

  if (storyCount == 0) {

    Serial.println("没有检测到故事！");

    return;
  }

  int8_t index = findStoryIndex(currentStory);

  if (index < 0) {

    Serial.println("当前故事不存在！");

    return;
  }

  uint8_t count = episodeCounts[index];

  if (count == 0) {

    Serial.println("当前故事没有可播放曲目！");

    return;
  }

  if (currentEpisode < 1 ||
      currentEpisode > count) {

    currentEpisode = 1;
  }

  uint16_t data =
    ((uint16_t)currentStory << 8) |
    currentEpisode;

  sendMp3Command(0x0F, 0, data);

  Serial.print("播放故事文件夹：");

  if (currentStory < 10) Serial.print("0");

  Serial.print(currentStory);

  Serial.print("，曲目：");
  Serial.println(currentEpisode);
}

// =====================================================
// 检测 MP3 模块播放结束通知
// 当前模块实测：CMD 0x4C 表示播放结束
// =====================================================
bool checkPlayFinished() {

  static uint8_t buffer[10];
  static uint8_t index = 0;

  while (mp3Serial.available()) {

    uint8_t data = mp3Serial.read();

    // 寻找帧头
    if (index == 0) {
      if (data != 0x7E) {
        continue;
      }
    } else if (data == 0x7E) {

      // 接收过程中再次遇到帧头，重新同步
      buffer[0] = 0x7E;
      index = 1;
      continue;
    }

    buffer[index++] = data;

    if (index == 10) {

      index = 0;

      // 检查帧格式
      if (buffer[0] != 0x7E ||
          buffer[1] != 0xFF ||
          buffer[2] != 0x06 ||
          buffer[9] != 0xEF) {
        continue;
      }

      // 校验和
      uint16_t checksum = 0 -
        (buffer[1] + buffer[2] + buffer[3] +
         buffer[4] + buffer[5] + buffer[6]);

      uint16_t receivedChecksum =
        ((uint16_t)buffer[7] << 8) | buffer[8];

      if (checksum != receivedChecksum) {
        continue;
      }

      // 只处理 CMD 0x4C
      if (buffer[3] == 0x4C) {

        uint16_t trackNumber =
          ((uint16_t)buffer[5] << 8) | buffer[6];

        Serial.println();
        Serial.println("检测到 MP3 播放结束通知！");
        Serial.print("CMD：0x4C，参数：");
        Serial.println(trackNumber);

        return true;
      }
    }
  }

  return false;
}

// =====================================================
// 上一个故事
// =====================================================
void previousStory() {

  if (storyCount == 0) return;

  int8_t index = findStoryIndex(currentStory);

  if (index < 0) {
    index = 0;
  }

  if (index > 0) {
    index--;
  } else {
    index = storyCount - 1;
  }

  currentStory = storyFolders[index];
  currentEpisode = 1;

  playEpisode();
  saveSettings();
}

// =====================================================
// 下一个故事
// =====================================================
void nextStory() {

  if (storyCount == 0) return;

  int8_t index = findStoryIndex(currentStory);

  if (index < 0) {
    index = 0;
  }

  index++;

  if (index >= storyCount) {
    index = 0;
  }

  currentStory = storyFolders[index];
  currentEpisode = 1;

  playEpisode();
  saveSettings();
}

// =====================================================
// 上一集
// =====================================================
void previousEpisode() {

  if (storyCount == 0) return;

  int8_t index = findStoryIndex(currentStory);

  if (index < 0) return;

  uint8_t count = episodeCounts[index];

  if (count == 0) return;

  if (currentEpisode > 1) {
    currentEpisode--;
  } else {
    currentEpisode = count;
  }

  playEpisode();
  saveSettings();
}

// =====================================================
// 下一集
// =====================================================
void nextEpisode() {

  if (storyCount == 0) return;

  int8_t index = findStoryIndex(currentStory);

  if (index < 0) return;

  uint8_t count = episodeCounts[index];

  if (count == 0) return;

  if (currentEpisode < count) {
    currentEpisode++;
  } else {
    currentEpisode = 1;
  }

  playEpisode();
  saveSettings();
}

// =====================================================
// 音量增加
// =====================================================
void volumeUp() {

  if (currentVolume < 30) {

    currentVolume++;

    sendMp3Command(0x06, 0, currentVolume);

    Serial.print("音量：");
    Serial.println(currentVolume);

    saveSettings();
  }
}

// =====================================================
// 音量减少
// =====================================================
void volumeDown() {

  if (currentVolume > 0) {

    currentVolume--;

    sendMp3Command(0x06, 0, currentVolume);

    Serial.print("音量：");
    Serial.println(currentVolume);

    saveSettings();
  }
}

// =====================================================
// 初始化
// =====================================================
void setup() {

  Serial.begin(9600);
  mp3Serial.begin(9600);

  // 初始化按键
  for (uint8_t i = 0; i < 6; i++) {
    pinMode(buttons[i].pin, INPUT_PULLUP);
  }

  Serial.println();
  Serial.println("故事机启动...");

  // 等待 MP3 模块完成上电初始化
  delay(2500);

  // 选择 TF 卡
  sendMp3Command(0x09, 0, 2);

  delay(500);

  // 自动扫描故事
  scanStories();

  // 读取上次保存的位置
  loadSettings();

  // 扫描结束后再次明确停止模块
  Serial.println("扫描结束，停止 MP3 模块...");

  sendMp3Command(0x16, 0, 0);

  delay(300);

  // 设置音量
  sendMp3Command(0x06, 0, currentVolume);

  delay(300);

  // 自动播放上次的位置
  if (storyCount > 0) {

    Serial.println("开始正式播放...");

    playEpisode();

  } else {

    Serial.println("TF 卡中没有检测到故事文件夹！");
  }

  Serial.println("故事机初始化完成！");
}

// =====================================================
// 主循环
// =====================================================
void loop() {

  // =========================================
  // 自动播放下一集
  // =========================================
  if (checkPlayFinished()) {

    Serial.println("等待 100ms，准备播放下一集...");

    delay(100);

    // 清除可能残留的接收数据
    while (mp3Serial.available()) {
      mp3Serial.read();
    }

    // 自动切换下一集
    nextEpisode();

    Serial.println("自动切换下一集完成！");
  }

  // =========================================
  // 按键处理
  // =========================================
  if (buttonPressed(buttons[0])) {
    previousStory();
  }

  if (buttonPressed(buttons[1])) {
    nextStory();
  }

  if (buttonPressed(buttons[2])) {
    previousEpisode();
  }

  if (buttonPressed(buttons[3])) {
    nextEpisode();
  }

  if (buttonPressed(buttons[4])) {
    volumeUp();
  }

  if (buttonPressed(buttons[5])) {
    volumeDown();
  }
}
