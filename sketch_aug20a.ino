#include <Adafruit_GFX.h>
#include <Adafruit_PCD8544.h>

// Constructor order:
// CLK, DIN, D/C, CE, RST
Adafruit_PCD8544 lcd(26, 25, 24, 23, 22);

void drawKukuFace() {
  lcd.clearDisplay();

  // Left eye
  lcd.fillCircle(25, 19, 9, BLACK);
  lcd.fillCircle(25, 19, 4, WHITE);
  lcd.fillCircle(25, 19, 2, BLACK);

  // Right eye
  lcd.fillCircle(59, 19, 9, BLACK);
  lcd.fillCircle(59, 19, 4, WHITE);
  lcd.fillCircle(59, 19, 2, BLACK);

  // Happy mouth
  lcd.drawCircle(42, 30, 10, BLACK);
  lcd.fillRect(30, 20, 25, 10, WHITE);

  // Name
  lcd.setTextSize(1);
  lcd.setTextColor(BLACK);
  lcd.setCursor(25, 40);
  lcd.print("KUKU");

  lcd.display();
}

void setup() {
  lcd.begin();
  lcd.setContrast(55);  // Adjust later if needed: try 45 to 65
  drawKukuFace();
}

void loop() {
}