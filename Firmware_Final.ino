// Firmware_Final
// Reconexion automatica Wi-Fi en ESP32 - modos Station (STA) y Access Point (AP).
//
//  - Deteccion asincronica de la caida (eventos de Wi-Fi + verificacion de respaldo)
//  - Reconexion automatica (o manual) y metricas: reconexiones, tiempo sin conexion,
//    tiempo de reconexion, disponibilidad, historial de caidas
//  - Modo AP: seguimiento de clientes (MAC, RSSI, motivos de desconexion), deteccion de
//    caida del AP, reinicio del AP, reinicio preventivo sin clientes
//  - Motor (driver L9110S) como indicador: gira con servicio activo, se detiene sin servicio
//  - Tarea inyectora de fallas (solo provoca la caida; no la recupera)
//  - Pagina web con modo, estado, metricas, historial y controles
//
// El modo se elige por el Monitor Serie (teclas 1 / 2) o desde la pagina web y queda guardado.
// Monitor Serie: 115200 baudios. Enviar 'h' para ver el menu.

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ESPmDNS.h>
#include <esp_wifi.h>
#include <esp_system.h>
#include "pagina.h"

// ======================= Configuracion =======================
// Modo STA: red a la que se conecta el ESP32 (2,4 GHz)
const char* WIFI_SSID = "MERCUSYS";
const char* WIFI_PASS = "Jose.1991";

// Modo AP: red que crea el ESP32
const char* AP_SSID = "WIFI4433";
const char* AP_PASS = "jldp1991";          // minimo 8 caracteres

// Pines (asignacion propuesta, a confirmar con el cableado real)
const int PIN_MOTOR_IA = 25;   // -> A-IA del L9110S
const int PIN_MOTOR_IB = 26;   // -> A-IB del L9110S
const int PIN_LED      = 2;    // LED integrado
const int VELOCIDAD    = 255;  // 0-255 (PWM)

// Tiempos
const unsigned long INTERVALO_REINTENTO      = 5000;   // ms entre reintentos
const unsigned long ESPERA_ANTES_REINICIO_AP = 2000;   // ms entre detectar la caida del AP y reiniciarlo
const unsigned long TIEMPO_ASENTAMIENTO      = 3000;   // ms en que un AP recien iniciado se considera sano
const unsigned long TIEMPO_GRACIA            = 30000;  // ms sin clientes antes del reinicio preventivo
const unsigned long INTERVALO_REPORTE        = 10000;  // ms entre reportes periodicos en AP

// Valores iniciales de las opciones (se pueden cambiar en ejecucion)
const bool          INYECTOR_INICIAL         = true;
const unsigned long INTERVALO_FALLAS_INICIAL = 60000;  // ms con servicio activo antes de provocar una caida
const bool          RECONEXION_AUTO_INICIAL  = true;
const bool          PREVENTIVO_INICIAL       = true;
const bool          APAGAR_RADIO             = false;  // STA: false = desconecta del router, true = apaga el Wi-Fi

const char* NOMBRE_HOST = "esp32-tdp2";   // acceso por nombre: http://esp32-tdp2.local

const int MAX_EVENTOS = 20;

// ======================= Estado =======================
struct Evento {
  unsigned long t;         // momento de la caida (ms desde el arranque)
  unsigned long duracion;  // ms sin servicio
  int motivo;
  bool provocada;
};

Evento eventos[MAX_EVENTOS];
int nEventos = 0;
int idxEvento = 0;

WebServer server(80);
Preferences prefs;

bool modoAP = false;                       // se lee al arrancar

volatile bool servicioOk = false;          // STA: conectado al router | AP: AP operativo
volatile bool huboConexion = false;
volatile bool evCaida = false;             // eventos de STA (los escribe el handler)
volatile int  evMotivo = 0;
volatile unsigned long tEvento = 0;
volatile int  ultimoMotivoCliente = 0;     // AP: ultimo motivo de desconexion de un cliente

volatile bool inyectorActivo = INYECTOR_INICIAL;
volatile unsigned long intervaloFallas = INTERVALO_FALLAS_INICIAL;
volatile bool reconexionAuto = RECONEXION_AUTO_INICIAL;
volatile bool reinicioPreventivo = PREVENTIVO_INICIAL;
volatile bool pedidoInyeccion = false;
volatile unsigned long tPedido = 0;
volatile bool pedidoKick = false;
volatile unsigned long tPedidoKick = 0;
volatile bool pedidoReconexion = false;
volatile bool inyeccionActiva = false;
volatile unsigned long tInyeccion = 0;

bool reinicioPendiente = false;
unsigned long tReinicio = 0;

unsigned long tInicioPerdida = 0;
unsigned long tDeteccion = 0;
unsigned long tPrimerIntento = 0;
unsigned long tUltimoIntento = 0;
unsigned long tUltimaRecuperacion = 0;
unsigned long tInicioMedicion = 0;
bool caidaProvocada = false;
int motivoCaida = 0;

// AP
unsigned long ultimoInicioAP = 0;
bool apInicioOk = false;
int clientes = 0;
int clientesPrev = 0;
unsigned long sinClientesDesde = 0;
unsigned long ultimoReporte = 0;
unsigned int reiniciosPreventivos = 0;

bool motorGirando = false;

// Metricas
unsigned int reconexiones = 0;
unsigned long ultimaPerdida = 0;
unsigned long ultimaReconexion = 0;
unsigned long perdidaTotal = 0;

// ======================= Utilidades =======================
void ts() { Serial.printf("[%9.3f s] ", millis() / 1000.0); }

const char* textoMotivo(int r) {
  switch (r) {
    case -1:  return "AP_CAIDO";
    case 0:   return "SIN_DATO";
    case 1:   return "UNSPECIFIED";
    case 2:   return "AUTH_EXPIRE";
    case 3:   return "AUTH_LEAVE";
    case 4:   return "ASSOC_EXPIRE";
    case 5:   return "ASSOC_TOOMANY";
    case 8:   return "ASSOC_LEAVE";
    case 15:  return "4WAY_TIMEOUT";
    case 200: return "BEACON_TIMEOUT";
    case 201: return "NO_AP_FOUND";
    case 202: return "AUTH_FAIL";
    case 205: return "CONN_FAIL";
    default:  return "OTRO";
  }
}

const char* textoReset() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "POWERON (encendido o boton EN)";
    case ESP_RST_SW:       return "SW (reinicio por software)";
    case ESP_RST_PANIC:    return "PANIC (error del programa)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "WATCHDOG";
    case ESP_RST_BROWNOUT: return "BROWNOUT (tension baja)";
    default:               return "OTRO";
  }
}

String macATexto(const uint8_t* m) {
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(b);
}

// ======================= Motor =======================
// Se usa analogWrite en ambos pines para no mezclar PWM con digitalWrite
void motorAdelante() { analogWrite(PIN_MOTOR_IA, VELOCIDAD); analogWrite(PIN_MOTOR_IB, 0); }
void motorAtras()    { analogWrite(PIN_MOTOR_IA, 0);         analogWrite(PIN_MOTOR_IB, VELOCIDAD); }
void motorDetener()  { analogWrite(PIN_MOTOR_IA, 0);         analogWrite(PIN_MOTOR_IB, 0); }

// STA: gira con conexion. AP: gira con el AP operativo y al menos un cliente.
void actualizarMotor() {
  bool debe = servicioOk && (!modoAP || clientes > 0);
  if (debe == motorGirando) return;
  motorGirando = debe;
  digitalWrite(PIN_LED, debe ? HIGH : LOW);
  if (debe) motorAtras(); else motorDetener();
}

void probarMotor() {
  Serial.println("\n===== INICIO DE PRUEBA DEL MOTOR =====");

  // 1. Detener
  Serial.println("MOTOR DETENIDO");
  motorDetener();
  delay(1000);

  // 2. Adelante
  Serial.println("MOTOR ADELANTE");
  motorAdelante();
  delay(3000);

  // 3. Detener antes de invertir
  Serial.println("PAUSA ANTES DE INVERTIR");
  motorDetener();
  delay(1000);

  // 4. Atrás
  Serial.println("MOTOR ATRAS");
  motorAtras();
  delay(3000);

  // 5. Detener
  Serial.println("MOTOR DETENIDO - FIN DE PRUEBA");
  motorDetener();

  Serial.println("===== PRUEBA FINALIZADA =====\n");
}

// ======================= Eventos de Wi-Fi (asincronicos) =======================
void onEventoWiFi(WiFiEvent_t evento, WiFiEventInfo_t info) {
  switch (evento) {
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      if (!modoAP && !evCaida) {
        evMotivo = info.wifi_sta_disconnected.reason;
        tEvento = millis();
        evCaida = true;
      }
      break;
    case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
      ts(); Serial.printf("Cliente conectado: %s\n", macATexto(info.wifi_ap_staconnected.mac).c_str());
      break;
    case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
      ultimoMotivoCliente = info.wifi_ap_stadisconnected.reason;
      ts(); Serial.printf("Cliente desconectado: %s (motivo %d %s)\n",
                          macATexto(info.wifi_ap_stadisconnected.mac).c_str(),
                          ultimoMotivoCliente, textoMotivo(ultimoMotivoCliente));
      break;
    default:
      break;
  }
}

// ======================= Historial / metricas =======================
void registrarEvento(unsigned long t, unsigned long dur, int motivo, bool prov) {
  eventos[idxEvento] = {t, dur, motivo, prov};
  idxEvento = (idxEvento + 1) % MAX_EVENTOS;
  if (nEventos < MAX_EVENTOS) nEventos++;
}

void reiniciarMetricas() {
  reconexiones = 0;
  ultimaPerdida = ultimaReconexion = perdidaTotal = 0;
  reiniciosPreventivos = 0;
  nEventos = 0;
  idxEvento = 0;
  tInicioMedicion = millis();
  ts(); Serial.println("Metricas reiniciadas.");
}

// Acceso por nombre (mDNS): http://esp32-tdp2.local
void iniciarMDNS() {
  MDNS.end();
  if (MDNS.begin(NOMBRE_HOST)) {
    MDNS.addService("http", "tcp", 80);
    ts(); Serial.printf("Acceso por nombre: http://%s.local\n", NOMBRE_HOST);
  }
}

// ======================= Caida / recuperacion (comun a STA y AP) =======================
void marcarCaida(unsigned long ahora) {
  servicioOk = false;
  caidaProvocada = inyeccionActiva;
  tDeteccion = ahora;
  if (inyeccionActiva)           tInicioPerdida = tInyeccion;
  else if (!modoAP && evCaida)   tInicioPerdida = tEvento;
  else                           tInicioPerdida = ahora;
  motivoCaida = modoAP ? -1 : (evCaida ? evMotivo : 0);
  evCaida = false;
  tPrimerIntento = 0;
  apInicioOk = false;
  clientes = 0;
  clientesPrev = 0;
  sinClientesDesde = 0;
  actualizarMotor();
  ts();
  if (modoAP) Serial.print("AP CAIDO detectado.");
  else        Serial.printf("CONEXION PERDIDA (motivo %d %s).", motivoCaida, textoMotivo(motivoCaida));
  if (caidaProvocada) Serial.printf(" [provocada] Tiempo de deteccion: %.3f s", (ahora - tInyeccion) / 1000.0);
  Serial.println(" Motor detenido.");
  if (!reconexionAuto) {
    ts(); Serial.println("Reconexion automatica desactivada: esperando orden de reconexion (tecla x o web).");
  }
}

void marcarRecuperada(unsigned long ahora) {
  servicioOk = true;
  evCaida = false;
  tUltimaRecuperacion = ahora;
  sinClientesDesde = 0;
  clientesPrev = 0;
  server.close();
  server.begin();                      // por si el Wi-Fi se apago y encendio
  iniciarMDNS();
  if (!huboConexion) {
    huboConexion = true;
    tInicioMedicion = ahora;
    ts();
    if (modoAP) { Serial.print("AP OPERATIVO. IP: "); Serial.println(WiFi.softAPIP()); }
    else        { Serial.print("CONECTADO. IP: ");    Serial.println(WiFi.localIP()); }
    return;
  }
  unsigned long perdida = ahora - tInicioPerdida;
  unsigned long reco = tPrimerIntento ? ahora - tPrimerIntento : perdida;
  reconexiones++;
  ultimaPerdida = perdida;
  ultimaReconexion = reco;
  perdidaTotal += perdida;
  registrarEvento(tInicioPerdida, perdida, motivoCaida, caidaProvocada);
  inyeccionActiva = false;
  ts();
  Serial.printf("%s (#%u). Sin servicio: %.3f s | Reconexion: %.3f s | IP: ",
                modoAP ? "AP RECUPERADO" : "RECONECTADO", reconexiones,
                perdida / 1000.0, reco / 1000.0);
  Serial.println(modoAP ? WiFi.softAPIP() : WiFi.localIP());
}

// ======================= Modo STA =======================
void intentarConexionSTA() {
  if (WiFi.getMode() == WIFI_OFF) {
    WiFi.mode(WIFI_STA);
  } else {
    WiFi.disconnect();
  }
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}

void actualizarSTA(unsigned long ahora) {
  bool ok = (WiFi.status() == WL_CONNECTED);
  if (servicioOk && !ok) {
    marcarCaida(ahora);
  } else if (!servicioOk && ok) {
    marcarRecuperada(ahora);
    return;
  }
  if (servicioOk) return;

  bool primera = (tPrimerIntento == 0);
  bool reintentoAuto = (reconexionAuto || !huboConexion) &&
                       (primera || ahora - tUltimoIntento >= INTERVALO_REINTENTO);
  if (pedidoReconexion || reintentoAuto) {
    pedidoReconexion = false;
    if (primera) tPrimerIntento = ahora;
    tUltimoIntento = ahora;
    ts(); Serial.println(primera ? "Intentando reconexion..." : "Reintentando conexion...");
    intentarConexionSTA();
  }
}

// ======================= Modo AP =======================
bool iniciarAP() {
  WiFi.mode(WIFI_AP);
  apInicioOk = WiFi.softAP(AP_SSID, AP_PASS);
  ultimoInicioAP = millis();
  ts(); Serial.printf("AP %s (%s). IP: ", apInicioOk ? "iniciado" : "ERROR al iniciar", AP_SSID);
  Serial.println(WiFi.softAPIP());
  return apInicioOk;
}

// Sano = modo AP y direccion IP valida (durante los primeros segundos tras iniciar se da por sano)
bool apOperativo() {
  if (apInicioOk && millis() - ultimoInicioAP < TIEMPO_ASENTAMIENTO) return true;
  wifi_mode_t m = WiFi.getMode();
  bool modoOk = (m == WIFI_AP || m == WIFI_AP_STA);
  return modoOk && WiFi.softAPIP() != IPAddress(0, 0, 0, 0);
}

void seguimientoClientes(unsigned long ahora) {
  clientes = WiFi.softAPgetStationNum();
  if (clientes != clientesPrev) {
    ts(); Serial.printf("Clientes conectados: %d\n", clientes);
    if (clientesPrev > 0 && clientes == 0) {
      ts(); Serial.printf("TODOS LOS CLIENTES SE DESCONECTARON (ultimo motivo %d %s). Motor detenido.\n",
                          ultimoMotivoCliente, textoMotivo(ultimoMotivoCliente));
    }
    clientesPrev = clientes;
  }

  if (clientes == 0) {
    if (sinClientesDesde == 0) sinClientesDesde = ahora;
    else if (reinicioPreventivo && ahora - sinClientesDesde >= TIEMPO_GRACIA) {
      ts(); Serial.printf("%lu s sin clientes: reinicio preventivo del AP.\n", TIEMPO_GRACIA / 1000);
      WiFi.softAPdisconnect(true);
      delay(300);
      iniciarAP();
      reiniciosPreventivos++;
      sinClientesDesde = 0;
    }
  } else {
    sinClientesDesde = 0;
  }

  if (ahora - ultimoReporte >= INTERVALO_REPORTE) {
    ultimoReporte = ahora;
    ts(); Serial.printf("[AP OK] clientes: %d | reconexiones: %u | reinicios preventivos: %u\n",
                        clientes, reconexiones, reiniciosPreventivos);
    wifi_sta_list_t lista;
    if (esp_wifi_ap_get_sta_list(&lista) == ESP_OK) {
      for (int i = 0; i < lista.num; i++) {
        Serial.printf("            %s  RSSI %d dBm\n", macATexto(lista.sta[i].mac).c_str(), lista.sta[i].rssi);
      }
    }
  }
}

void actualizarAP(unsigned long ahora) {
  bool operativo = apOperativo();

  if (servicioOk) {
    if (!operativo) { marcarCaida(ahora); return; }
    seguimientoClientes(ahora);
    return;
  }

  if (!huboConexion) {                 // arranque
    if (operativo) marcarRecuperada(ahora);
    return;
  }

  bool primera = (tPrimerIntento == 0);
  bool reinicioAuto = reconexionAuto && ahora - tDeteccion >= ESPERA_ANTES_REINICIO_AP &&
                      (primera || ahora - tUltimoIntento >= INTERVALO_REINTENTO);
  if (pedidoReconexion || reinicioAuto) {
    pedidoReconexion = false;
    if (primera) tPrimerIntento = ahora;
    tUltimoIntento = ahora;
    ts(); Serial.println("Reiniciando el AP...");
    if (iniciarAP()) marcarRecuperada(millis());
  }
}

// ======================= Inyector de fallas =======================
void inyectarFalla() {
  tInyeccion = millis();
  inyeccionActiva = true;
  ts();
  if (modoAP) {
    Serial.println("INYECTOR: se apaga el AP.");
    WiFi.softAPdisconnect(true);
  } else {
    Serial.println("INYECTOR: se corta la conexion Wi-Fi.");
    WiFi.disconnect(APAGAR_RADIO);
  }
}

// Desconecta a todos los clientes del AP (el AP sigue activo)
void desconectarClientes() {
  ts(); Serial.println("Se desconectan todos los clientes del AP.");
  esp_wifi_deauth_sta(0);
}

// Tarea (FreeRTOS): decide cuando provocar una caida periodica. La caida la ejecuta loop().
void tareaInyector(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    unsigned long ahora = millis();
    if (inyectorActivo && servicioOk && !inyeccionActiva && !pedidoInyeccion &&
        ahora - tUltimaRecuperacion >= intervaloFallas) {
      tPedido = ahora - 300;
      pedidoInyeccion = true;
    }
  }
}

void ejecutarOrdenes(unsigned long ahora) {
  if (pedidoInyeccion && ahora - tPedido >= 300) {   // 300 ms para que la web alcance a responder
    pedidoInyeccion = false;
    if (servicioOk && !inyeccionActiva) inyectarFalla();
  }
  if (pedidoKick && ahora - tPedidoKick >= 300) {
    pedidoKick = false;
    if (modoAP && servicioOk) desconectarClientes();
  }
}

// ======================= Configuracion guardada =======================
// Las opciones se guardan en la memoria del ESP32 y sobreviven a cortes de luz.
void guardarConfig() {
  prefs.begin("cfg", false);
  prefs.putBool("inyAct", inyectorActivo);
  prefs.putULong("inyInt", intervaloFallas);
  prefs.putBool("auto", reconexionAuto);
  prefs.putBool("prev", reinicioPreventivo);
  prefs.end();
}

void restaurarValoresDelCodigo() {
  prefs.begin("cfg", false);
  prefs.clear();
  prefs.end();
  ts(); Serial.println("Configuracion guardada borrada. Reiniciando con los valores del codigo (modo STA)...");
  reinicioPendiente = true;
  tReinicio = millis() + 600;
}

// ======================= Modo guardado =======================
void guardarModoYReiniciar(bool ap) {
  prefs.begin("cfg", false);
  prefs.putBool("modoAP", ap);
  prefs.end();
  ts(); Serial.printf("Modo %s guardado. Reiniciando...\n", ap ? "AP" : "STA");
  reinicioPendiente = true;
  tReinicio = millis() + 600;
}

// ======================= Web =======================
String jsonEstado() {
  unsigned long ahora = millis();
  unsigned long perdidaActual = (!servicioOk && huboConexion) ? ahora - tInicioPerdida : 0;
  double medido = (double)(ahora - tInicioMedicion);
  double disp = (huboConexion && medido > 0)
                  ? 100.0 * (1.0 - (double)(perdidaTotal + perdidaActual) / medido) : 100.0;
  if (disp < 0) disp = 0;
  double prom = reconexiones ? (double)perdidaTotal / reconexiones : 0;

  String j;
  j.reserve(3000);
  j += "{\"modo\":\"";     j += modoAP ? "AP" : "STA";
  j += "\",\"conectado\":"; j += servicioOk ? "true" : "false";
  j += ",\"motor\":";      j += motorGirando ? "true" : "false";
  j += ",\"ssid\":\"";     j += modoAP ? AP_SSID : WIFI_SSID;
  j += "\",\"ip\":\"";     j += modoAP ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
  j += "\",\"rssi\":";     j += modoAP ? 0 : WiFi.RSSI();
  j += ",\"clientes\":";   j += clientes;
  j += ",\"uptime\":";     j += ahora;
  j += ",\"reconexiones\":"; j += reconexiones;
  j += ",\"ultimaPerdida\":"; j += ultimaPerdida;
  j += ",\"ultimaReconexion\":"; j += ultimaReconexion;
  j += ",\"promedio\":";   j += String(prom, 1);
  j += ",\"perdidaTotal\":"; j += perdidaTotal + perdidaActual;
  j += ",\"disponibilidad\":"; j += String(disp, 2);
  j += ",\"reinicios\":";  j += reiniciosPreventivos;
  j += ",\"inyector\":";   j += inyectorActivo ? "true" : "false";
  j += ",\"intervalo\":";  j += (unsigned long)(intervaloFallas / 1000);
  j += ",\"auto\":";       j += reconexionAuto ? "true" : "false";
  j += ",\"preventivo\":"; j += reinicioPreventivo ? "true" : "false";

  j += ",\"lista\":[";
  if (modoAP && servicioOk) {
    wifi_sta_list_t lista;
    if (esp_wifi_ap_get_sta_list(&lista) == ESP_OK) {
      for (int i = 0; i < lista.num; i++) {
        if (i) j += ",";
        j += "{\"mac\":\""; j += macATexto(lista.sta[i].mac);
        j += "\",\"rssi\":"; j += (int)lista.sta[i].rssi;
        j += "}";
      }
    }
  }
  j += "]";

  j += ",\"eventos\":[";
  for (int k = 0; k < nEventos; k++) {          // del mas nuevo al mas viejo
    int i = (idxEvento - 1 - k + MAX_EVENTOS) % MAX_EVENTOS;
    if (k) j += ",";
    j += "{\"t\":";  j += eventos[i].t;
    j += ",\"d\":";  j += eventos[i].duracion;
    j += ",\"m\":\""; j += textoMotivo(eventos[i].motivo);
    j += "\",\"p\":"; j += eventos[i].provocada ? "true" : "false";
    j += "}";
  }
  j += "]}";
  return j;
}

void configurarWeb() {
  server.on("/", HTTP_GET, []() { server.send(200, "text/html", PAGINA); });
  server.on("/estado", HTTP_GET, []() {
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", jsonEstado());
  });
  server.on("/falla", HTTP_POST, []() {
    tPedido = millis();
    pedidoInyeccion = true;
    server.send(200, "text/plain", "ok");
  });
  server.on("/clientes", HTTP_POST, []() {
    tPedidoKick = millis();
    pedidoKick = true;
    server.send(200, "text/plain", "ok");
  });
  server.on("/reconectar", HTTP_POST, []() {
    pedidoReconexion = true;
    server.send(200, "text/plain", "ok");
  });
  server.on("/reset", HTTP_POST, []() {
    reiniciarMetricas();
    server.send(200, "text/plain", "ok");
  });
  server.on("/auto", HTTP_POST, []() {
    reconexionAuto = server.arg("activo") == "1";
    guardarConfig();
    ts(); Serial.printf("Reconexion automatica %s\n", reconexionAuto ? "activada" : "desactivada");
    server.send(200, "text/plain", "ok");
  });
  server.on("/preventivo", HTTP_POST, []() {
    reinicioPreventivo = server.arg("activo") == "1";
    guardarConfig();
    ts(); Serial.printf("Reinicio preventivo %s\n", reinicioPreventivo ? "activado" : "desactivado");
    server.send(200, "text/plain", "ok");
  });
  server.on("/inyector", HTTP_POST, []() {
    if (server.hasArg("activo")) inyectorActivo = server.arg("activo") == "1";
    if (server.hasArg("intervalo")) {
      long s = server.arg("intervalo").toInt();
      if (s < 10) s = 10;
      if (s > 3600) s = 3600;
      intervaloFallas = (unsigned long)s * 1000UL;
    }
    guardarConfig();
    ts(); Serial.printf("Inyector: %s, cada %lu s\n", inyectorActivo ? "activo" : "inactivo",
                        (unsigned long)(intervaloFallas / 1000));
    server.send(200, "text/plain", "ok");
  });
  server.on("/modo", HTTP_POST, []() {
    bool ap = server.arg("ap") == "1";
    server.send(200, "text/plain", "ok");
    guardarModoYReiniciar(ap);
  });
  server.begin();
}

// ======================= Monitor Serie =======================
void mostrarMenu() {
  Serial.println();
  Serial.println("================ MENU ================");
  Serial.printf ("Modo actual: %s\n", modoAP ? "ACCESS POINT (AP)" : "STATION (STA)");
  Serial.println("1 = pasar a modo STA (reinicia)    2 = pasar a modo AP (reinicia)");
  Serial.println("f = provocar caida ahora");
  Serial.println("c = (AP) desconectar a todos los clientes");
  Serial.println("i = inyector automatico on/off     + / - = intervalo del inyector (10 s)");
  Serial.println("a = reconexion automatica on/off   x = reconectar ahora (manual)");
  Serial.println("p = (AP) reinicio preventivo on/off");
  Serial.println("s = estado    r = reiniciar metricas    m = prueba del motor    h = este menu");
  Serial.println("d = borrar la configuracion guardada y volver a los valores del codigo (reinicia)");
  Serial.println("======================================");
}

void mostrarEstado() {
  ts();
  Serial.printf("Modo %s | servicio: %s | clientes: %d | reconexiones: %u | motor: %s\n",
                modoAP ? "AP" : "STA", servicioOk ? "activo" : "caido", clientes,
                reconexiones, motorGirando ? "girando" : "detenido");
  ts();
  Serial.printf("Inyector: %s (%lu s) | reconexion auto: %s | preventivo AP: %s | disponibilidad medida desde %.1f s\n",
                inyectorActivo ? "on" : "off", (unsigned long)(intervaloFallas / 1000),
                reconexionAuto ? "on" : "off", reinicioPreventivo ? "on" : "off",
                tInicioMedicion / 1000.0);
}

void atenderComandos() {
  while (Serial.available()) {
    char c = Serial.read();
    switch (c) {
      case 'h': mostrarMenu(); break;
      case 's': mostrarEstado(); break;
      case '1': guardarModoYReiniciar(false); break;
      case '2': guardarModoYReiniciar(true); break;
      case 'f': tPedido = millis() - 300; pedidoInyeccion = true; break;
      case 'c': tPedidoKick = millis() - 300; pedidoKick = true; break;
      case 'i':
        inyectorActivo = !inyectorActivo;
        guardarConfig();
        ts(); Serial.printf("Inyector %s\n", inyectorActivo ? "activado" : "desactivado");
        break;
      case '+':
        if (intervaloFallas < 3600000UL) intervaloFallas += 10000;
        guardarConfig();
        ts(); Serial.printf("Intervalo del inyector: %lu s\n", (unsigned long)(intervaloFallas / 1000));
        break;
      case '-':
        if (intervaloFallas > 10000UL) intervaloFallas -= 10000;
        guardarConfig();
        ts(); Serial.printf("Intervalo del inyector: %lu s\n", (unsigned long)(intervaloFallas / 1000));
        break;
      case 'a':
        reconexionAuto = !reconexionAuto;
        guardarConfig();
        ts(); Serial.printf("Reconexion automatica %s\n", reconexionAuto ? "activada" : "desactivada");
        break;
      case 'x': pedidoReconexion = true; break;
      case 'p':
        reinicioPreventivo = !reinicioPreventivo;
        guardarConfig();
        ts(); Serial.printf("Reinicio preventivo %s\n", reinicioPreventivo ? "activado" : "desactivado");
        break;
      case 'r': reiniciarMetricas(); break;
      case 'd': restaurarValoresDelCodigo(); break;
      case 'm': probarMotor(); break;
      default: break;     // se ignoran saltos de linea y otros caracteres
    }
  }
}

// ======================= setup / loop =======================
void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(PIN_MOTOR_IA, OUTPUT);
  pinMode(PIN_MOTOR_IB, OUTPUT);
  pinMode(PIN_LED, OUTPUT);
  motorDetener();

  prefs.begin("cfg", true);
  modoAP = prefs.getBool("modoAP", false);
  inyectorActivo = prefs.getBool("inyAct", INYECTOR_INICIAL);
  intervaloFallas = prefs.getULong("inyInt", INTERVALO_FALLAS_INICIAL);
  reconexionAuto = prefs.getBool("auto", RECONEXION_AUTO_INICIAL);
  reinicioPreventivo = prefs.getBool("prev", PREVENTIVO_INICIAL);
  prefs.end();

  Serial.println();
  Serial.printf("Motivo del ultimo reinicio: %s\n", textoReset());
  mostrarMenu();

  WiFi.persistent(false);
  WiFi.onEvent(onEventoWiFi);
  WiFi.mode(modoAP ? WIFI_AP : WIFI_STA);   // inicializa la pila de red antes de crear el servidor web
  WiFi.setAutoReconnect(false);   // la recuperacion la hace este firmware
  configurarWeb();
  xTaskCreate(tareaInyector, "inyector", 6144, nullptr, 1, nullptr);

  if (modoAP) {
    iniciarAP();
  } else {
    ts(); Serial.printf("Conectando a %s ...\n", WIFI_SSID);
    tPrimerIntento = millis();
    tUltimoIntento = tPrimerIntento;
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }
}

void loop() {
  atenderComandos();
  unsigned long ahora = millis();
  if (modoAP) actualizarAP(ahora); else actualizarSTA(ahora);
  ejecutarOrdenes(ahora);
  actualizarMotor();
  server.handleClient();
  if (reinicioPendiente && ahora >= tReinicio) ESP.restart();
  delay(1);
}
