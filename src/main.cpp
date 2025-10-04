#include <Arduino.h>
#include <LiquidCrystal.h>

#define PIN_BTN_A 22
#define PIN_BUZZ  8   // buzzer pasivo: D8 -> señal, GND -> negativo

// RS, E, D4, D5, D6, D7 (ajusta si cableaste distinto)
LiquidCrystal lcd(7, 6, 5, 4, 3, 2);

// -------- Estados ----------
enum State { ST_MENU, ST_PLAY, ST_GAMEOVER, ST_WIN };
State st = ST_MENU;
uint32_t stateEnterMs = 0;     // Para temporizar 2 s en GAMEOVER/WIN

// -------- LCD / escenario ----------
const uint8_t COLS=16, ROWS=2;
const uint8_t PLAYER_X=1;
const uint8_t ROW_TOP=0, ROW_GROUND=1;

// -------- Jugador ----------
const uint16_t JUMP_MS = 680;          // salto ajustado (ligeramente corto)
const uint16_t RUN_FRAME_MS = 130;

uint8_t  playerRow = ROW_GROUND;
bool     isJumping = false;
uint32_t jumpEndsAt = 0;

uint8_t  runFrame = 0;               // 0/1
uint32_t nextRunToggle = 0;

bool lastBtnA = HIGH;                // botón "ideal" sin debounce

// -------- Tiempo de juego / dificultad ----------
uint16_t tickMs = 150;               // empieza lento y amigable
uint32_t lastTick = 0;
const uint16_t TICK_MIN_MS = 90;     // límite para que siga siendo ganable
const uint16_t DIFF_STEP_MS = 8000;  // cada 8 s
const uint8_t  DIFF_DELTA_MS = 5;    // acelera 5 ms
uint32_t lastSpeedUpMs = 0;

// -------- Puntaje ----------
uint8_t  scoreVis = 0;               // 0..99
uint32_t lastScoreUp = 0;
const uint16_t SCORE_STEP_MS = 1200; // sube con el tiempo

// -------- Obstáculos ----------
enum ObType : uint8_t { OB_ROCK=0, OB_SPIKE=1, OB_BIRD=2 };
struct Ob {
  bool active=false;
  ObType type=OB_ROCK;
  uint8_t row=ROW_GROUND;  // 0/1
  int8_t x=COLS-1;
};
const uint8_t MAX_OBS = 8;
Ob obs[MAX_OBS];

// Probabilidades por tick (patrones) con sesgo a piso
const uint8_t P_SIMPLE       = 15; // uno solo (piso sesgado)
const uint8_t P_TREN_CORTO   = 5;  // dos en la misma fila (separados 3 cols)
const uint8_t P_ZIGZAG       = 4;  // arriba/bajo/arriba (o inverso), paso 3
const uint8_t P_ESCALERA     = 2;  // tres arriba con un hueco, paso 3
const uint8_t P_PAREJA_AVES  = 2;  // dos aves separadas por 3 columnas

// Espaciado entre spawns
int8_t  spawnCooldownCols = 0;
const uint8_t SPAWN_COOLDOWN_BASE = 7;

// -------- Sprites (stickman cabeza cuadrada, brazos en “L”) --------
// RUN0: pierna izq. delante
byte CH_RUN0[8] = {
  B01110, B01110, B10111, B10100, B00100, B01010, B10001, B00000
};
// RUN1: pierna der. delante
byte CH_RUN1[8] = {
  B01110, B01110, B10111, B10100, B00100, B10001, B01010, B00000
};
// JUMP: compacto
byte CH_JUMP[8] = {
  B01110, B01110, B10111, B10100, B01110, B01010, B00000, B00000
};
// ROCAS, PICOS, AVE
byte CH_ROCK[8]  = { B11111,B11111,B11111,B11111,B11111,B11111,B11111,B11111 };
byte CH_SPIKE[8] = { B00100,B01010,B10101,B00100,B01010,B10101,B00100,B00000 };
byte CH_BIRD[8]  = { B10001,B01010,B00100,B01110,B10101,B00100,B00000,B00000 };

// ---------- Audio no bloqueante ----------
struct ToneStep { uint16_t freq; uint16_t dur; };   // dur en ms
struct ToneSeq  {
  const ToneStep* steps=nullptr;
  uint8_t count=0, index=0;
  bool playing=false;
  bool loop=false;          // << soporte de loop para música de menú
  uint32_t until=0;
} audio;

void playNote(uint16_t freq, uint16_t dur){
  if (freq) tone(PIN_BUZZ, freq);
  else      noTone(PIN_BUZZ);
  audio.playing = true;
  audio.index = 0;
  audio.count = 1;
  audio.steps = nullptr; // nota simple
  audio.loop  = false;
  audio.until = millis() + dur;
}
void playSeq(const ToneStep* steps, uint8_t count){
  if (!steps || count==0){ noTone(PIN_BUZZ); audio.playing=false; audio.loop=false; return; }
  audio.steps = steps;
  audio.count = count;
  audio.index = 0;
  audio.playing = true;
  audio.loop  = false;
  tone(PIN_BUZZ, steps[0].freq);
  audio.until = millis() + steps[0].dur;
}
void playSeqLoop(const ToneStep* steps, uint8_t count){
  if (!steps || count==0){ noTone(PIN_BUZZ); audio.playing=false; audio.loop=false; return; }
  audio.steps = steps;
  audio.count = count;
  audio.index = 0;
  audio.playing = true;
  audio.loop  = true;
  tone(PIN_BUZZ, steps[0].freq);
  audio.until = millis() + steps[0].dur;
}
void stopSeq(){
  audio.playing = false;
  audio.loop = false;
  noTone(PIN_BUZZ);
}
void audioUpdate(){
  if (!audio.playing) return;
  uint32_t now = millis();
  if (now >= audio.until){
    if (audio.steps == nullptr){
      noTone(PIN_BUZZ);
      audio.playing = false;
      audio.loop = false;
      return;
    }
    audio.index++;
    if (audio.index >= audio.count){
      if (audio.loop){
        audio.index = 0; // reinicia loop
        tone(PIN_BUZZ, audio.steps[audio.index].freq);
        audio.until = now + audio.steps[audio.index].dur;
      } else {
        noTone(PIN_BUZZ);
        audio.playing = false;
      }
      return;
    }
    tone(PIN_BUZZ, audio.steps[audio.index].freq);
    audio.until = now + audio.steps[audio.index].dur;
  }
}
// SFX
inline void sfxJump(){         playNote(1400, 80); }
inline void sfxHit(){  static const ToneStep s[]={{440,180},{300,200}}; playSeq(s,2); }
inline void sfxWin(){  static const ToneStep s[]={{880,120},{1175,120},{1568,180}}; playSeq(s,3); }



// === MENÚ: "Metroidvania Pulse" — fast ver. ===
// Mismo motivo; duraciones ~210–280 ms.

const ToneStep MEGA_LOOP[] = {
  // Ostinato (motor)
  {147,220},  // D3
  {220,220},  // A3
  {147,220},  // D3
  {220,220},  // A3

  // Frase A (motivo principal)
  {294,260},  // D4
  {349,250},  // F4
  {440,270},  // A4
  {392,250},  // G4
  {349,260},  // F4
  {330,250},  // E4
  {294,280},  // D4

  // Ancla al suelo
  {147,220},  // D3
  {220,220},  // A3

  // Frase B (color modal)
  {466,250},  // Bb4
  {392,250},  // G4
  {349,260},  // F4
  {523,270},  // C5
  {587,280},  // D5

  // Descenso y coda
  {220,230},  // A3
  {330,240},  // E4
  {349,250},  // F4
  {294,270},  // D4
  {147,270}   // D3
};
const uint8_t MEGA_LOOP_LEN = sizeof(MEGA_LOOP)/sizeof(MEGA_LOOP[0]);




















inline void startMenuMusic(){ playSeqLoop(MEGA_LOOP, MEGA_LOOP_LEN); }
inline void stopMenuMusic(){  stopSeq(); }

// ---------- Helpers de dibujo ----------
void draw(uint8_t r,uint8_t c,uint8_t ch){ if(c>=0 && c<COLS) { lcd.setCursor(c,r); lcd.write(ch);} }
void clearCell(uint8_t r,uint8_t c){ if(c>=0 && c<COLS) { lcd.setCursor(c,r); lcd.write(' ');} }

void renderScoreRight(){
  uint8_t d = (scoreVis > 99) ? 99 : scoreVis;
  lcd.setCursor(COLS-2, 0);
  lcd.print((int)(d/10));
  lcd.print((int)(d%10));
}
void renderPlayer(){
  clearCell(ROW_TOP, PLAYER_X);
  clearCell(ROW_GROUND, PLAYER_X);
  if (isJumping) draw(ROW_TOP, PLAYER_X, 2);               // JUMP
  else           draw(ROW_GROUND, PLAYER_X, (runFrame?1:0));// RUN
}
uint8_t obToChar(ObType t){
  switch(t){
    case OB_ROCK:  return 3;
    case OB_SPIKE: return 4;
    case OB_BIRD:  return 5;
  }
  return 3;
}
void renderObstacles(){
  for (auto &o : obs) if (o.active){
    if (o.x >= 0 && o.x < COLS){
      draw(o.row, o.x, obToChar(o.type));
    }
  }
}

// ---------- Lógica de obstáculos ----------
// Regla global: NO colocar obstáculo si hay otro a ≤2 columnas (deja ≥2 vacías entre medio)
bool proximityExists(int8_t x){
  for (auto &o:obs) if (o.active && abs(o.x - x) <= 2) return true;
  return false;
}
bool slotFree(){ for(auto &o:obs) if(!o.active) return true; return false; }
bool addOb(ObType t, uint8_t row, int8_t x){
  if (proximityExists(x)) return false; // respeta separación global
  for (auto &o:obs) if(!o.active){ o.active=true; o.type=t; o.row=row; o.x=x; return true; }
  return false;
}
bool canSpawnInRow(uint8_t row){
  // protección por fila en zona de entrada
  for (auto &o:obs) if(o.active && o.row==row && o.x >= (COLS - 4)) return false;
  return true;
}

// Sesgo a piso: devuelve fila con 70% prob. de suelo
uint8_t weightedRow(){
  return (random(100) < 70) ? ROW_GROUND : ROW_TOP;
}

void spawnPattern(){
  if (!slotFree() || spawnCooldownCols>0) return;

  uint8_t roll = random(100);

  // ESCALERA (arriba, paso 3): x=15,12,9 (uno se omite)
  if (roll < P_ESCALERA){
    if (canSpawnInRow(ROW_TOP)){
      int8_t xs[3] = { 15, 12, 9 };
      uint8_t skip = random(3);
      for (uint8_t i=0;i<3;i++){
        if (i==skip) continue;
        ObType t = (random(100)<50)?OB_SPIKE:OB_ROCK;
        addOb(t, ROW_TOP, xs[i]);
      }
      spawnCooldownCols = SPAWN_COOLDOWN_BASE + 2;
    }
    return;
  }
  roll -= P_ESCALERA;

  // ZIGZAG (paso 3): arriba, abajo, arriba (o viceversa)
  if (roll < P_ZIGZAG){
    uint8_t r0 = (random(100)<60)?ROW_GROUND:ROW_TOP; // leve sesgo a empezar abajo
    uint8_t r1 = (r0==ROW_TOP)?ROW_GROUND:ROW_TOP;
    int8_t x0=15, x1=12, x2=9;

    if (canSpawnInRow(r0) && canSpawnInRow(r1)){
      ObType t0 = (r0==ROW_TOP) ? ((random(100)<60)?OB_BIRD:OB_SPIKE)
                                : ((random(100)<75)?OB_ROCK:OB_SPIKE);
      ObType t1 = (r1==ROW_TOP) ? ((random(100)<60)?OB_BIRD:OB_SPIKE)
                                : ((random(100)<75)?OB_ROCK:OB_SPIKE);
      ObType t2 = (r0==ROW_TOP) ? ((random(100)<60)?OB_BIRD:OB_SPIKE)
                                : ((random(100)<75)?OB_ROCK:OB_SPIKE);
      addOb(t0, r0, x0);
      addOb(t1, r1, x1);
      addOb(t2, r0, x2);
      spawnCooldownCols = SPAWN_COOLDOWN_BASE + 2;
    }
    return;
  }
  roll -= P_ZIGZAG;

  // PAREJA DE AVES (arriba): x=15 y x=12
  if (roll < P_PAREJA_AVES){
    if (canSpawnInRow(ROW_TOP)){
      addOb(OB_BIRD, ROW_TOP, 15);
      addOb(OB_BIRD, ROW_TOP, 12);
      spawnCooldownCols = SPAWN_COOLDOWN_BASE + 1;
    }
    return;
  }
  roll -= P_PAREJA_AVES;

  // TREN CORTO (sesgo a piso): misma fila, x=15 y x=12
  if (roll < P_TREN_CORTO){
    uint8_t row = weightedRow();
    if (canSpawnInRow(row)){
      ObType t = (row==ROW_TOP) ? ((random(100)<60)?OB_BIRD:OB_SPIKE)
                                : ((random(100)<75)?OB_ROCK:OB_SPIKE);
      addOb(t, row, 15);
      addOb(t, row, 12);
      spawnCooldownCols = SPAWN_COOLDOWN_BASE + 2;
    }
    return;
  }
  roll -= P_TREN_CORTO;

  // SIMPLE (sesgo a piso): intenta x=15
  if (roll < P_SIMPLE){
    uint8_t row = weightedRow();
    if (canSpawnInRow(row)){
      ObType t = (row==ROW_TOP) ? ((random(100)<60)?OB_BIRD:OB_SPIKE)
                                : ((random(100)<80)?OB_ROCK:OB_SPIKE);
      addOb(t, row, 15);
      spawnCooldownCols = SPAWN_COOLDOWN_BASE;
    }
  }
}

void advanceObstaclesAndCollide(){
  for (auto &o:obs) if (o.active){
    o.x--;
    // Colisión con el jugador (fila lógica correcta)
    if (o.x == PLAYER_X && o.row == playerRow){
      st = ST_GAMEOVER;
      // Mensaje inmediato y temporizador de 2 s
      lcd.clear();
      lcd.setCursor(2,0); lcd.print("GAME OVER");
      lcd.setCursor(0,1); lcd.print("Volviendo al menu");
      stateEnterMs = millis();
      sfxHit();             // sonido de choque/perder
      return; // no redibujar el mundo este tick
    }
    // Sale de pantalla
    if (o.x < 0) o.active = false;
  }
}

// ---------- Puntaje ----------
void updateScoreByTime(){
  if (st != ST_PLAY) return;
  uint32_t now = millis();
  if (now - lastScoreUp >= SCORE_STEP_MS){
    lastScoreUp = now;
    if (scoreVis < 99) {
      scoreVis++;
      if (scoreVis == 99){
        st = ST_WIN;
        lcd.clear();
        lcd.setCursor(2,0); lcd.print(" YOU  WIN! ");
        lcd.setCursor(0,1); lcd.print("Volviendo al menu");
        stateEnterMs = now;
        sfxWin();          // sonido de victoria
      }
    }
  }
}

// ---------- Pantallas ----------
void showMenu(){
  lcd.clear();
  lcd.setCursor(0,0); lcd.print("RUNNER");
  lcd.setCursor(0,1); lcd.print("A=Empezar");
  scoreVis = 0;
  startMenuMusic(); // <<<<< música de menú en bucle
}

void enterPlay(){
  stopMenuMusic();  // <<<<< detiene música al iniciar juego
  lcd.clear();
  // reset jugador
  playerRow = ROW_GROUND;
  isJumping = false;
  runFrame = 0;
  nextRunToggle = millis() + RUN_FRAME_MS;
  // reset obstáculos
  for (auto &o:obs) o = Ob{};
  spawnCooldownCols = 0;
  // tiempos
  tickMs = 150; lastTick = millis();
  lastSpeedUpMs = millis();
  lastScoreUp = millis();
  scoreVis = 0;
  // primer render
  renderPlayer();
  renderScoreRight();
}

// ---------- Setup / Loop ----------
static inline bool tickReady(){
  uint32_t now = millis();
  if (now - lastTick >= tickMs){ lastTick = now; return true; }
  return false;
}

void setup(){
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BUZZ, OUTPUT);
  lcd.begin(COLS, ROWS);

  // cargar caracteres
  lcd.createChar(0, CH_RUN0);
  lcd.createChar(1, CH_RUN1);
  lcd.createChar(2, CH_JUMP);
  lcd.createChar(3, CH_ROCK);
  lcd.createChar(4, CH_SPIKE);
  lcd.createChar(5, CH_BIRD);

  randomSeed(analogRead(A0)+millis());
  showMenu();
}

void loop(){
  // Actualiza audio siempre (música del menú y SFX)
  audioUpdate();

  bool btnA = digitalRead(PIN_BTN_A);

  switch (st){
    case ST_MENU:
      if (lastBtnA==HIGH && btnA==LOW){ enterPlay(); st = ST_PLAY; }
      break;

    case ST_PLAY: {
      // salto: actualiza también playerRow para colisiones correctas
      if (lastBtnA==HIGH && btnA==LOW){
        if (!isJumping){
          isJumping   = true;
          jumpEndsAt  = millis() + JUMP_MS;
          playerRow   = ROW_TOP;
          renderPlayer();
          sfxJump();      // sonido de salto
        }
      }
      // caída automática
      if (isJumping && millis() >= jumpEndsAt){
        isJumping = false;
        playerRow = ROW_GROUND;
        renderPlayer();
      }
      // animación de correr (solo suelo)
      if (!isJumping && millis() >= nextRunToggle){
        runFrame ^= 1;
        nextRunToggle += RUN_FRAME_MS;
        renderPlayer();
      }

      // Dificultad progresiva: acelera cada 8 s hasta 90 ms
      if (millis() - lastSpeedUpMs >= DIFF_STEP_MS){
        lastSpeedUpMs += DIFF_STEP_MS;
        if (tickMs > TICK_MIN_MS){
          tickMs = (tickMs > TICK_MIN_MS + DIFF_DELTA_MS) ? (tickMs - DIFF_DELTA_MS) : TICK_MIN_MS;
        }
      }

      // TICK del mundo
      if (tickReady()){
        if (spawnCooldownCols > 0) spawnCooldownCols--;
        spawnPattern();
        advanceObstaclesAndCollide();

        // Si pasamos a GAMEOVER/WIN, no redibujar mundo este tick
        if (st != ST_PLAY) break;

        lcd.clear();
        renderPlayer();
        renderObstacles();
        renderScoreRight();
      }

      // Puntaje por tiempo
      updateScoreByTime();
    } break;

    case ST_GAMEOVER:
      if (millis() - stateEnterMs >= 2000){
        st = ST_MENU;
        showMenu(); // al volver, la música de menú se reanuda
      }
      break;

    case ST_WIN:
      if (millis() - stateEnterMs >= 2000){
        st = ST_MENU;
        showMenu(); // idem
      }
      break;
  }

  lastBtnA = btnA;
}











