#pragma once

// BMO Focus Controller — clean-room OLED UI.  It owns no Bmo artwork,
// sprites, or fonts; every screen uses the shared BMO 3x5 renderer.
namespace BmoFocus {

constexpr int16_t FOCUS_CIRCLE_CX = 97;
constexpr int16_t FOCUS_CIRCLE_CY = 32;
enum Gesture { G_NONE, G_TAP, G_DOUBLE_TAP, G_HOLD };
enum Kind { POMODORO, TIMER, STOPWATCH };
enum State { MENU, SETUP, RUNNING, PAUSED, BREAK_BLINK, BREAK_TYPE, BREAK_RUN, TIMER_DONE };

static State state = MENU;
static Kind kind = POMODORO;
static uint8_t menuIndex = 0;
static uint8_t pomodoroMinutes = 25;
static uint16_t timerMinutes = 0;
static unsigned long remaining = 0, stopwatch = 0, focused = 0;
static unsigned long lastTick = 0, lastDraw = 0, stateAt = 0;
static unsigned long pendingSeconds = 0;
static uint16_t pendingSessions = 0;
static uint16_t pendingSessionStarts = 0;
static bool countedSession = false, exitRequested = false, visible = true;
static uint8_t typed = 0;
static bool setupPop = false, pausePop = false;

static const uint8_t DIGITS[10][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},{7,5,7,5,7},{7,5,7,1,7}
};

static unsigned long shown() { return kind == STOPWATCH ? stopwatch : remaining; }
static bool hourMode(unsigned long seconds) { return kind == TIMER && timerMinutes >= 100; }
static void formatTime(unsigned long seconds, char* out, bool forceHours = false) {
  const bool hours = forceHours || hourMode(seconds) || (kind == STOPWATCH && seconds >= 360000UL);
  const unsigned long major = hours ? seconds / 3600UL : seconds / 60UL;
  const unsigned long minor = hours ? (seconds % 3600UL) / 60UL : seconds % 60UL;
  snprintf(out, 6, "%02lu:%02lu", major > 99 ? 99 : major, minor);
}
static void blank() { display.clearDisplay(); display.fillScreen(SH110X_WHITE); }
static void header(const char* name) {
  blank(); drawBmoUiText("BMO//FOCUS", 5, 3, SH110X_BLACK, 2, 2);
  display.drawFastHLine(4, 14, 120, SH110X_BLACK);
  for (int16_t x = 5; x < 124; x += 6) display.drawPixel(x, 16, SH110X_BLACK);
  if (name) drawBmoUiText(name, (128 - (int16_t)strlen(name) * 4) / 2, 19, SH110X_BLACK);
}
static void footer(const char* left, const char* right) {
  display.drawFastHLine(4, 54, 120, SH110X_BLACK);
  if (left && left[0]) drawBmoUiText(left, 7, 57, SH110X_BLACK);
  if (right && right[0]) {
    const int16_t width = (int16_t)strlen(right) * 4;
    const int16_t rightX = left && left[0] ? 121 - width : (128 - width) / 2;
    drawBmoUiText(right, rightX, 57, SH110X_BLACK);
  }
}
// These are deliberately hand-drawn OLED glyphs, traced from the approved
// Focus-menu reference.  The old geometric circle/hourglass icons made the
// three rows look unrelated to the reference at native 128x64 scale.
static const uint8_t POMODORO_GLYPH[9] = {
  0b00111100, 0b00111100, 0b01000010, 0b10000001, 0b10000011,
  0b10000001, 0b10000001, 0b01000010, 0b00111100
};
static const uint8_t TIMER_GLYPH[8] = {
  0b00111100, 0b01001010, 0b10001001, 0b10001001,
  0b10000111, 0b10000001, 0b01000010, 0b00111100
};
static const uint8_t STOPWATCH_GLYPH[10] = {
  0b00111100, 0b00111100, 0b00111101, 0b01001010, 0b10001001,
  0b10001001, 0b10000001, 0b10000001, 0b01000010, 0b00111100
};
static void glyphRows(const uint8_t* rows, uint8_t height, int16_t x, int16_t y, uint16_t ink) {
  for (uint8_t row = 0; row < height; ++row)
    for (uint8_t col = 0; col < 8; ++col)
      if (rows[row] & (1 << (7 - col))) display.drawPixel(x + col, y + row, ink);
}
static void glyph(uint8_t which, int16_t x, int16_t y, uint16_t ink) {
  if (which == 0) glyphRows(POMODORO_GLYPH, 9, x, y, ink);
  else if (which == 1) glyphRows(TIMER_GLYPH, 8, x, y, ink);
  else glyphRows(STOPWATCH_GLYPH, 10, x, y, ink);
}
static void menuFooter() {
  // Menu footer is one pixel lower and its two clauses are independently
  // positioned in the approved reference (not right-justified like setup).
  display.drawFastHLine(4, 55, 120, SH110X_BLACK);
  drawBmoUiText("TAP > NEXT", 16, 58, SH110X_BLACK);
  drawBmoUiText("HOLD > OPEN", 68, 58, SH110X_BLACK);
}
static void drawMenu() {
  state = MENU; header(nullptr);
  const char* labels[] = {"POMODORO", "TIMER", "STOPWATCH"};
  for (uint8_t i = 0; i < 3; ++i) {
    // Reference grid: label tops 21, 32, 43; selected bar y=19..28.
    const int16_t labelY = 21 + i * 11; const bool selected = i == menuIndex;
    if (selected) display.fillRect(4, labelY - 2, 120, 10, SH110X_BLACK);
    const uint16_t ink = selected ? SH110X_WHITE : SH110X_BLACK;
    const int16_t iconY = i == 0 ? 19 : (i == 1 ? 32 : 41);
    glyph(i, 8, iconY, ink); drawBmoUiText(labels[i], 26, labelY, ink);
    if (selected) drawBmoUiText(">", 116, labelY, ink);
  }
  menuFooter(); display.display();
}
static void digit(int16_t x, int16_t y, uint8_t value, uint8_t scale, uint8_t stretchX = 0) {
  // A one-pixel horizontal overhang is the setup-control acknowledgement.
  // It gives the changed digits a tiny elastic stretch without moving the
  // baseline, changing the clock's layout, or colliding with BREAK text.
  for (uint8_t r=0;r<5;r++) for (uint8_t c=0;c<3;c++)
    if (DIGITS[value][r] & (1 << (2-c)))
      display.fillRect(x+c*scale,y+r*scale,scale + stretchX,scale,SH110X_BLACK);
}
static void drawSetupClock(unsigned long seconds, bool forceHours = false, bool stretch = false) {
  const bool hours = forceHours || hourMode(seconds);
  const unsigned long major = hours ? seconds / 3600UL : seconds / 60UL;
  const unsigned long minor = hours ? (seconds % 3600UL) / 60UL : seconds % 60UL;
  const uint8_t v[]={(uint8_t)((major/10)%10),(uint8_t)(major%10),(uint8_t)((minor/10)%10),(uint8_t)(minor%10)};
  // Exact setup grid from the approved references: 3x5 digits at 4 px,
  // x=30/46 : 72/88 and y=27, leaving the header and footer untouched.
  const uint8_t s=4, stretchX=stretch ? 1 : 0; const int16_t y=27;
  digit(30,y,v[0],s,stretchX); digit(46,y,v[1],s,stretchX);
  display.fillRect(62,y+4,s,s,SH110X_BLACK); display.fillRect(62,y+15,s,s,SH110X_BLACK);
  digit(72,y,v[2],s,stretchX); digit(88,y,v[3],s,stretchX);
  if(hours) drawBmoUiText("H",104,43,SH110X_BLACK);
}
static void drawClock(unsigned long seconds, bool show = true, bool forceHours = false) {
  blank(); if (!show) { display.display(); return; }
  const bool hours = forceHours || hourMode(seconds) || (kind == STOPWATCH && seconds >= 360000UL);
  const unsigned long major = hours ? seconds / 3600UL : seconds / 60UL;
  const unsigned long minor = hours ? (seconds % 3600UL) / 60UL : seconds % 60UL;
  const uint8_t v[]={(uint8_t)((major/10)%10),(uint8_t)(major%10),(uint8_t)((minor/10)%10),(uint8_t)(minor%10)};
  const uint8_t s=6; int16_t x=13; const int16_t y=17;
  digit(x,y,v[0],s); x+=24; digit(x,y,v[1],s); x+=24;
  display.fillRect(x,y+6,s,s,SH110X_BLACK); display.fillRect(x,y+18,s,s,SH110X_BLACK); x+=12;
  digit(x,y,v[2],s); x+=24; digit(x,y,v[3],s);
  if(hours) drawBmoUiText("H",111,52,SH110X_BLACK);
  display.display();
}
static void drawSetup() {
  const char* title = kind == POMODORO ? "POMODORO.SET" : (kind == TIMER ? "TIMER.SET" : "STOPWATCH.SET");
  header(title); const unsigned long seconds = kind == POMODORO ? pomodoroMinutes*60UL : (kind == TIMER ? timerMinutes*60UL : 0);
  drawSetupClock(seconds, kind == TIMER && timerMinutes >= 100, setupPop);
  if (kind == POMODORO) drawBmoUiText(pomodoroMinutes == 25 ? "BREAK: 05:00" : "BREAK: 10:00", 40, 48, SH110X_BLACK);
  if (kind == POMODORO) footer(pomodoroMinutes == 25 ? "TAP > 50/10" : "TAP > 25/5", "HOLD > START");
  else if (kind == TIMER) footer("TAP > +5 MIN", "HOLD > START");
  else footer("", "HOLD > START");
  display.display();
}
static void countSession() { if (!countedSession && focused >= 60UL) { countedSession=true; pendingSessions++; } }
static void start() {
  if (kind == POMODORO) remaining=pomodoroMinutes*60UL;
  else if (kind == TIMER) remaining=timerMinutes*60UL;
  else stopwatch=0;
  focused=0; countedSession=false; pendingSessionStarts++; state=RUNNING; lastTick=lastDraw=millis(); drawClock(shown());
}
static void drawBreakPrompt() {
  static const char msg[]="START BREAK"; char text[12]={}; if (typed>11) typed=11;
  for(uint8_t i=0;i<typed;i++) text[i]=msg[i]; blank(); drawBmoUiText(text,42,29,SH110X_BLACK);
  if (typed<11 && ((millis()-stateAt)/200UL)%2==0) display.drawFastVLine(42+typed*4,29,5,SH110X_BLACK); display.display();
}
static void updateRunning() {
  const unsigned long now=millis(); bool changed=false;
  while(now-lastTick>=1000UL) { lastTick+=1000UL; changed=true; if(kind==STOPWATCH) stopwatch++; else if(remaining) remaining--; focused++; pendingSeconds++; }
  countSession(); if(kind!=STOPWATCH && remaining==0) { if(kind==POMODORO){state=BREAK_BLINK;stateAt=now;visible=true;drawClock(0,true);}else{state=TIMER_DONE;stateAt=now;visible=true;drawClock(0,true);}return; }
  if(changed) drawClock(shown());
}
static void updatePaused() { const bool nowVisible=((millis()-stateAt)/500UL)%2==0; if(nowVisible!=visible){visible=nowVisible;drawClock(shown(),visible);} }
static void updateBreak() {
  const unsigned long now=millis();
  if(state==BREAK_BLINK){ bool v=((now-stateAt)/250UL)%2==0; if(v!=visible){visible=v;drawClock(0,v);} if(now-stateAt>=1500UL){state=BREAK_TYPE;stateAt=now;typed=0;drawBreakPrompt();} return; }
  if(state==BREAK_TYPE){ uint8_t n=(uint8_t)min(11UL,(now-stateAt)/95UL); if(n!=typed){typed=n;drawBreakPrompt();} if(typed==11 && now-stateAt>=1700UL){state=BREAK_RUN;remaining=(pomodoroMinutes==25?5UL:10UL)*60UL;lastTick=now;drawClock(remaining);} return; }
  bool changed=false; while(remaining && now-lastTick>=1000UL){lastTick+=1000UL;remaining--;changed=true;} if(!remaining){kind=POMODORO;menuIndex=0;drawMenu();} else if(changed) drawClock(remaining);
}
static void updateDone() { bool v=((millis()-stateAt)/250UL)%2==0; if(v!=visible){visible=v;drawClock(0,v);} if(millis()-stateAt>=2000UL){kind=TIMER;menuIndex=1;drawMenu();} }
static void handle(Gesture g) {
  if(g==G_NONE)return; if(g==G_DOUBLE_TAP){ if(state==MENU){exitRequested=true;return;} kind=(Kind)menuIndex;drawMenu();return; }
  if(state==MENU){if(g==G_TAP){menuIndex=(menuIndex+1)%3;drawMenu();}else if(g==G_HOLD){kind=(Kind)menuIndex;if(kind==TIMER)timerMinutes=0;setupPop=false;state=SETUP;drawSetup();}return;}
  if(state==SETUP){if(g==G_TAP){if(kind==POMODORO)pomodoroMinutes=pomodoroMinutes==25?50:25;else if(kind==TIMER){timerMinutes+=5;if(timerMinutes>5995)timerMinutes=0;} setupPop=true;stateAt=millis();drawSetup();}else if(g==G_HOLD && (kind!=TIMER||timerMinutes)){start();}return;}
  if(state==RUNNING&&(g==G_TAP||g==G_HOLD)){state=PAUSED;stateAt=millis();visible=true;pausePop=true;drawClock(shown());return;}
  if(state==PAUSED&&g==G_TAP){state=RUNNING;lastTick=lastDraw=millis();pausePop=false;drawClock(shown());}
}
static void begin(){exitRequested=false;pendingSeconds=0;pendingSessions=0;pendingSessionStarts=0;menuIndex=0;kind=POMODORO;pomodoroMinutes=25;timerMinutes=0;drawMenu();}
static void update(int raw){if(raw>=G_NONE&&raw<=G_HOLD)handle((Gesture)raw); if(state==SETUP&&setupPop&&millis()-stateAt>=180UL){setupPop=false;drawSetup();} else if(state==RUNNING)updateRunning(); else if(state==PAUSED)updatePaused(); else if(state==BREAK_BLINK||state==BREAK_TYPE||state==BREAK_RUN)updateBreak(); else if(state==TIMER_DONE)updateDone();}
static bool consumeExitToMainMenu(){bool value=exitRequested;exitRequested=false;return value;}
static unsigned long consumeStudySeconds(){unsigned long value=pendingSeconds;pendingSeconds=0;return value;}
static uint16_t consumeSessionCount(){uint16_t value=pendingSessions;pendingSessions=0;return value;}
static uint16_t consumeSessionStarts(){uint16_t value=pendingSessionStarts;pendingSessionStarts=0;return value;}
static bool canShowAchievement(){return state==MENU||state==SETUP;}
static void redrawCurrent(){if(state==MENU)drawMenu();else if(state==SETUP)drawSetup();else if(state==RUNNING||state==PAUSED)drawClock(shown(),state==RUNNING||visible);else if(state==BREAK_BLINK||state==BREAK_TYPE||state==BREAK_RUN)updateBreak();else updateDone();}
}
