/*
 * Dark Reign Advanced Renewal 0.2 launcher (DarkReign_Launcher.exe).
 *
 * A dark-themed settings window like the 0.x patch launchers: game language,
 * display, screen filter, mouse controls and a few gameplay display options.
 * "Play" writes dkreign_Advanced.ini (read by the game), puts the chosen game
 * language into dark\local (originals are kept in lang\en\), then starts
 * dkreign_Advanced.exe and waits for it. Hold Shift while starting to show the
 * window even when "start directly" is on.
 *
 * Built without an SDK (sdk/win32.h + import stubs): see build_launcher.sh.
 */
#include "win32.h"

void *memset(void *d, int c, unsigned n) { volatile unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, unsigned n) { volatile unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

#define VERSION_TEXT L"Advanced Renewal 0.2"
#define GENERIC_READ 0x80000000
#define GENERIC_WRITE 0x40000000
#define OPEN_EXISTING 3
#define CREATE_ALWAYS 2
#define OPEN_ALWAYS 4
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define INVALID_ATTR 0xFFFFFFFF

#define ID_GAMELANG 101
#define ID_MODE 102
#define ID_RATIO 103
#define ID_SIZE 104
#define ID_FILTER 105
#define ID_MOUSE 106
#define ID_FOG 107
#define ID_TABS 108
#define ID_SKIP 109
#define ID_LANG 110
#define ID_GAMESIZE 111
#define CHECK_FIRST ID_FOG
#define CHECK_LAST ID_SKIP

typedef struct {
    int gameLang;    /* index into kGameLangName */
    int mode;        /* 0 = window, 1 = fullscreen */
    int ratio;       /* index into kRatios */
    int width, height;
    int filter;      /* game [Display] Filter: 0 nearest, 1 linear, 2 Catmull-Rom, 3 Lanczos, 4 xBR */
    int mouse;       /* 0 = StarCraft style, 1 = original  ([Controls] Scheme = 1 - mouse) */
    int fog, tabs, skip;
    int gameSize;    /* index into kGameHeights */
} Settings;
static const int kGameHeights[4] = {720, 900, 1080, 4320};

static WCHAR g_dir[MAX_PATH];
static WCHAR g_ini[MAX_PATH], g_log[MAX_PATH], g_gameExe[MAX_PATH];
static WCHAR g_args[2048];
static HINSTANCE g_inst;
static HFONT g_font, g_smallFont, g_titleFont, g_boldFont;
static int g_dpi = 96;
static Settings g_s;
static int g_dialogResult;
static HWND g_wnd;
static int g_logOn = 1;

/* ---------------------------------------------------------------- launcher texts (Korean / English) */
enum {
    S_TITLE, S_GAMELANG, S_MODE, S_RATIO, S_SIZE, S_FILTER, S_MOUSE, S_WIN, S_FULL,
    S_F_NEAREST, S_F_LINEAR, S_F_CATMULL, S_F_LANCZOS, S_F_XBR, S_M_SC, S_M_ORIG,
    S_FOG, S_TABS, S_SKIP, S_SHIFT, S_CANCEL, S_PLAY, E_RUNNING, E_NOGAME, E_START, S_R43, S_R219,
    S_GAMESIZE, S_GS_720, S_GS_900, S_GS_1080, S_GS_NATIVE, S_COUNT
};
enum { L_KO, L_EN, L_JA, L_ZHS, L_ZHT, L_DE, L_FR, L_ES, L_RU, L_PT, L_PL, L_IT, L_COUNT };
static const WCHAR *kLangName[L_COUNT] = {
    L"한국어", L"English", L"日本語", L"简体中文", L"繁體中文", L"Deutsch", L"Français", L"Español",
    L"Русский", L"Português (BR)", L"Polski", L"Italiano",
};
static const WCHAR *kLangFont[L_COUNT] = {
    L"Malgun Gothic", L"Segoe UI", L"Yu Gothic UI", L"Microsoft YaHei UI", L"Microsoft JhengHei UI", L"Segoe UI",
    L"Segoe UI", L"Segoe UI", L"Segoe UI", L"Segoe UI", L"Segoe UI", L"Segoe UI",
};
static const WCHAR *kStr[L_COUNT][S_COUNT] = {
[L_KO] = {
    L"Dark Reign 실행 설정",
    L"게임 언어",
    L"화면 모드",
    L"화면 비율",
    L"창 크기",
    L"화면 필터",
    L"마우스 조작",
    L"창 모드",
    L"전체 화면",
    L"픽셀 그대로 (Nearest)",
    L"부드럽게 (Linear)",
    L"선명하게 (Catmull-Rom)",
    L"선명하게 (Lanczos)",
    L"픽셀 아트 확대 (xBR, 추천)",
    L"스타크래프트식 (왼쪽 선택, 오른쪽 명령)",
    L"원래 조작",
    L"부드러운 안개",
    L"명령·경로 탭을 고급 화면으로 열기",
    L"다음부터 이 창 없이 바로 시작",
    L"Shift를 누른 채 실행하면 이 창이 다시 나옵니다.",
    L"취소",
    L"게임 시작",
    L"게임이 이미 실행 중입니다.",
    L"이 폴더에서 dkreign_Advanced.exe를 찾지 못했습니다.\n런처는 게임과 같은 폴더에 두어야 합니다.",
    L"게임을 시작하지 못했습니다. (오류 %lu)",
    L"4:3 (게임 원래 비율)",
    L"21:9 (울트라와이드)",
    L"게임 화면 크기",
    L"720p (0.7.1과 같음, 추천)",
    L"900p",
    L"1080p",
    L"창 크기 그대로 (UI가 작아짐)",
},
[L_EN] = {
    L"Dark Reign launch settings",
    L"Game language",
    L"Display mode",
    L"Aspect ratio",
    L"Window size",
    L"Screen filter",
    L"Mouse controls",
    L"Window",
    L"Full screen",
    L"Pixels as they are (Nearest)",
    L"Smooth (Linear)",
    L"Sharp (Catmull-Rom)",
    L"Sharp (Lanczos)",
    L"Pixel-art upscale (xBR, recommended)",
    L"StarCraft style (left selects, right orders)",
    L"Original",
    L"Smooth fog",
    L"Open order and path tabs in advanced view",
    L"Start directly next time",
    L"Hold Shift while starting to see this window again.",
    L"Cancel",
    L"Play",
    L"The game is already running.",
    L"dkreign_Advanced.exe was not found in this folder.\nKeep the launcher in the game folder.",
    L"Could not start the game. (error %lu)",
    L"4:3 (original)",
    L"21:9 (ultrawide)",
    L"Game screen size",
    L"720p (as 0.7.1, recommended)",
    L"900p",
    L"1080p",
    L"Window size (smaller interface)",
},
[L_JA] = {
    L"Dark Reign 起動設定",
    L"ゲーム言語",
    L"画面モード",
    L"画面比率",
    L"ウィンドウサイズ",
    L"画面フィルター",
    L"マウス操作",
    L"ウィンドウ",
    L"フルスクリーン",
    L"ピクセルそのまま (Nearest)",
    L"なめらか (Linear)",
    L"くっきり (Catmull-Rom)",
    L"くっきり (Lanczos)",
    L"ピクセルアート拡大 (xBR、推奨)",
    L"スタークラフト式 (左で選択、右で命令)",
    L"オリジナル",
    L"なめらかな霧",
    L"命令・経路タブを詳細表示で開く",
    L"次回からこの画面を出さずに起動",
    L"Shift を押しながら起動するとこの画面が出ます。",
    L"キャンセル",
    L"ゲーム開始",
    L"ゲームはすでに起動しています。",
    L"このフォルダーに dkreign_Advanced.exe が見つかりません。\nランチャーはゲームと同じフォルダーに置いてください。",
    L"ゲームを起動できませんでした。(エラー %lu)",
    L"4:3 (オリジナル)",
    L"21:9 (ウルトラワイド)",
    L"ゲーム画面サイズ",
    L"720p (0.7.1 と同じ、推奨)",
    L"900p",
    L"1080p",
    L"ウィンドウサイズのまま (UI が小さくなる)",
},
[L_ZHS] = {
    L"Dark Reign 启动设置",
    L"游戏语言",
    L"显示模式",
    L"画面比例",
    L"窗口大小",
    L"画面滤镜",
    L"鼠标操作",
    L"窗口",
    L"全屏",
    L"保持像素 (Nearest)",
    L"平滑 (Linear)",
    L"锐利 (Catmull-Rom)",
    L"锐利 (Lanczos)",
    L"像素画放大 (xBR，推荐)",
    L"星际争霸式 (左键选择，右键命令)",
    L"原版",
    L"平滑战争迷雾",
    L"以高级视图打开命令和路径标签",
    L"下次直接启动",
    L"启动时按住 Shift 可再次显示此窗口。",
    L"取消",
    L"开始游戏",
    L"游戏已在运行。",
    L"在此文件夹中找不到 dkreign_Advanced.exe。\n请将启动器放在游戏文件夹中。",
    L"无法启动游戏。(错误 %lu)",
    L"4:3 (原版)",
    L"21:9 (超宽)",
    L"游戏画面大小",
    L"720p (同 0.7.1，推荐)",
    L"900p",
    L"1080p",
    L"窗口大小 (界面变小)",
},
[L_ZHT] = {
    L"Dark Reign 啟動設定",
    L"遊戲語言",
    L"顯示模式",
    L"畫面比例",
    L"視窗大小",
    L"畫面濾鏡",
    L"滑鼠操作",
    L"視窗",
    L"全螢幕",
    L"保持像素 (Nearest)",
    L"平滑 (Linear)",
    L"銳利 (Catmull-Rom)",
    L"銳利 (Lanczos)",
    L"像素畫放大 (xBR，推薦)",
    L"星海爭霸式 (左鍵選取，右鍵命令)",
    L"原版",
    L"平滑戰爭迷霧",
    L"以進階檢視開啟命令和路徑分頁",
    L"下次直接啟動",
    L"啟動時按住 Shift 可再次顯示此視窗。",
    L"取消",
    L"開始遊戲",
    L"遊戲已在執行。",
    L"在此資料夾中找不到 dkreign_Advanced.exe。\n請將啟動器放在遊戲資料夾中。",
    L"無法啟動遊戲。(錯誤 %lu)",
    L"4:3 (原版)",
    L"21:9 (超寬)",
    L"遊戲畫面大小",
    L"720p (同 0.7.1，推薦)",
    L"900p",
    L"1080p",
    L"視窗大小 (介面變小)",
},
[L_DE] = {
    L"Dark Reign Starteinstellungen",
    L"Spielsprache",
    L"Anzeigemodus",
    L"Seitenverhältnis",
    L"Fenstergröße",
    L"Bildfilter",
    L"Maussteuerung",
    L"Fenster",
    L"Vollbild",
    L"Pixel unverändert (Nearest)",
    L"Weich (Linear)",
    L"Scharf (Catmull-Rom)",
    L"Scharf (Lanczos)",
    L"Pixelart-Vergrößerung (xBR, empfohlen)",
    L"StarCraft-Stil (links wählen, rechts befehlen)",
    L"Original",
    L"Weicher Nebel",
    L"Befehls- und Wegpunkt-Reiter erweitert öffnen",
    L"Beim nächsten Mal direkt starten",
    L"Beim Start Umschalt halten, um dieses Fenster wieder zu sehen.",
    L"Abbrechen",
    L"Spielen",
    L"Das Spiel läuft bereits.",
    L"dkreign_Advanced.exe wurde in diesem Ordner nicht gefunden.\nDer Launcher gehört in den Spielordner.",
    L"Das Spiel konnte nicht gestartet werden. (Fehler %lu)",
    L"4:3 (Original)",
    L"21:9 (Ultrawide)",
    L"Spielbildgröße",
    L"720p (wie 0.7.1, empfohlen)",
    L"900p",
    L"1080p",
    L"Fenstergröße (kleinere Oberfläche)",
},
[L_FR] = {
    L"Réglages de lancement de Dark Reign",
    L"Langue du jeu",
    L"Mode d'affichage",
    L"Format d'image",
    L"Taille de la fenêtre",
    L"Filtre d'image",
    L"Contrôle souris",
    L"Fenêtre",
    L"Plein écran",
    L"Pixels bruts (Nearest)",
    L"Lisse (Linear)",
    L"Net (Catmull-Rom)",
    L"Net (Lanczos)",
    L"Agrandissement pixel art (xBR, conseillé)",
    L"Style StarCraft (gauche sélectionne, droite ordonne)",
    L"Original",
    L"Brouillard adouci",
    L"Ouvrir les onglets ordres et chemins en vue avancée",
    L"Lancer directement la prochaine fois",
    L"Maintenez Maj au lancement pour revoir cette fenêtre.",
    L"Annuler",
    L"Jouer",
    L"Le jeu est déjà lancé.",
    L"dkreign_Advanced.exe est introuvable dans ce dossier.\nPlacez le lanceur dans le dossier du jeu.",
    L"Impossible de lancer le jeu. (erreur %lu)",
    L"4:3 (original)",
    L"21:9 (ultra-large)",
    L"Taille de l'image du jeu",
    L"720p (comme 0.7.1, conseillé)",
    L"900p",
    L"1080p",
    L"Taille de la fenêtre (interface plus petite)",
},
[L_ES] = {
    L"Ajustes de inicio de Dark Reign",
    L"Idioma del juego",
    L"Modo de pantalla",
    L"Relación de aspecto",
    L"Tamaño de ventana",
    L"Filtro de imagen",
    L"Control del ratón",
    L"Ventana",
    L"Pantalla completa",
    L"Píxeles tal cual (Nearest)",
    L"Suave (Linear)",
    L"Nítido (Catmull-Rom)",
    L"Nítido (Lanczos)",
    L"Ampliación pixel art (xBR, recomendado)",
    L"Estilo StarCraft (izquierdo selecciona, derecho ordena)",
    L"Original",
    L"Niebla suave",
    L"Abrir pestañas de órdenes y rutas en vista avanzada",
    L"Iniciar directamente la próxima vez",
    L"Mantén Mayús al iniciar para volver a ver esta ventana.",
    L"Cancelar",
    L"Jugar",
    L"El juego ya se está ejecutando.",
    L"No se encontró dkreign_Advanced.exe en esta carpeta.\nEl lanzador debe estar en la carpeta del juego.",
    L"No se pudo iniciar el juego. (error %lu)",
    L"4:3 (original)",
    L"21:9 (ultrapanorámico)",
    L"Tamaño de imagen del juego",
    L"720p (como 0.7.1, recomendado)",
    L"900p",
    L"1080p",
    L"Tamaño de ventana (interfaz más pequeña)",
},
[L_RU] = {
    L"Настройки запуска Dark Reign",
    L"Язык игры",
    L"Режим экрана",
    L"Соотношение сторон",
    L"Размер окна",
    L"Фильтр изображения",
    L"Управление мышью",
    L"Окно",
    L"Полный экран",
    L"Пиксели как есть (Nearest)",
    L"Сглаживание (Linear)",
    L"Чёткое (Catmull-Rom)",
    L"Чёткое (Lanczos)",
    L"Увеличение пиксель-арта (xBR, рекомендуется)",
    L"Как в StarCraft (левая выбирает, правая приказывает)",
    L"Оригинальное",
    L"Плавный туман",
    L"Открывать вкладки приказов и путей в расширенном виде",
    L"В следующий раз запускать сразу",
    L"Удерживайте Shift при запуске, чтобы снова увидеть это окно.",
    L"Отмена",
    L"Играть",
    L"Игра уже запущена.",
    L"В этой папке не найден dkreign_Advanced.exe.\nПоложите лаунчер в папку игры.",
    L"Не удалось запустить игру. (ошибка %lu)",
    L"4:3 (оригинал)",
    L"21:9 (сверхширокий)",
    L"Размер игрового экрана",
    L"720p (как в 0.7.1, рекомендуется)",
    L"900p",
    L"1080p",
    L"Размер окна (интерфейс меньше)",
},
[L_PT] = {
    L"Configurações de início do Dark Reign",
    L"Idioma do jogo",
    L"Modo de exibição",
    L"Proporção",
    L"Tamanho da janela",
    L"Filtro de imagem",
    L"Controle do mouse",
    L"Janela",
    L"Tela cheia",
    L"Pixels como estão (Nearest)",
    L"Suave (Linear)",
    L"Nítido (Catmull-Rom)",
    L"Nítido (Lanczos)",
    L"Ampliação de pixel art (xBR, recomendado)",
    L"Estilo StarCraft (esquerdo seleciona, direito ordena)",
    L"Original",
    L"Névoa suave",
    L"Abrir abas de ordens e rotas na visão avançada",
    L"Iniciar direto na próxima vez",
    L"Segure Shift ao iniciar para ver esta janela de novo.",
    L"Cancelar",
    L"Jogar",
    L"O jogo já está em execução.",
    L"dkreign_Advanced.exe não foi encontrado nesta pasta.\nDeixe o inicializador na pasta do jogo.",
    L"Não foi possível iniciar o jogo. (erro %lu)",
    L"4:3 (original)",
    L"21:9 (ultrawide)",
    L"Tamanho da tela do jogo",
    L"720p (como 0.7.1, recomendado)",
    L"900p",
    L"1080p",
    L"Tamanho da janela (interface menor)",
},
[L_PL] = {
    L"Ustawienia uruchamiania Dark Reign",
    L"Język gry",
    L"Tryb wyświetlania",
    L"Proporcje obrazu",
    L"Rozmiar okna",
    L"Filtr obrazu",
    L"Sterowanie myszą",
    L"Okno",
    L"Pełny ekran",
    L"Piksele bez zmian (Nearest)",
    L"Gładko (Linear)",
    L"Ostro (Catmull-Rom)",
    L"Ostro (Lanczos)",
    L"Powiększanie pixel artu (xBR, zalecane)",
    L"Jak w StarCraft (lewy zaznacza, prawy rozkazuje)",
    L"Oryginalne",
    L"Gładka mgła",
    L"Otwieraj karty rozkazów i ścieżek w widoku zaawansowanym",
    L"Następnym razem uruchom od razu",
    L"Przytrzymaj Shift przy uruchamianiu, aby znów zobaczyć to okno.",
    L"Anuluj",
    L"Graj",
    L"Gra już działa.",
    L"Nie znaleziono dkreign_Advanced.exe w tym folderze.\nUmieść launcher w folderze gry.",
    L"Nie udało się uruchomić gry. (błąd %lu)",
    L"4:3 (oryginalne)",
    L"21:9 (ultrapanoramiczne)",
    L"Rozmiar obrazu gry",
    L"720p (jak 0.7.1, zalecane)",
    L"900p",
    L"1080p",
    L"Rozmiar okna (mniejszy interfejs)",
},
[L_IT] = {
    L"Impostazioni di avvio di Dark Reign",
    L"Lingua del gioco",
    L"Modalità schermo",
    L"Proporzioni",
    L"Dimensione finestra",
    L"Filtro immagine",
    L"Controllo mouse",
    L"Finestra",
    L"Schermo intero",
    L"Pixel così come sono (Nearest)",
    L"Morbido (Linear)",
    L"Nitido (Catmull-Rom)",
    L"Nitido (Lanczos)",
    L"Ingrandimento pixel art (xBR, consigliato)",
    L"Stile StarCraft (sinistro seleziona, destro ordina)",
    L"Originale",
    L"Nebbia sfumata",
    L"Apri le schede ordini e percorsi in vista avanzata",
    L"Avvia direttamente la prossima volta",
    L"Tieni premuto Maiusc all'avvio per rivedere questa finestra.",
    L"Annulla",
    L"Gioca",
    L"Il gioco è già in esecuzione.",
    L"dkreign_Advanced.exe non trovato in questa cartella.\nTieni il launcher nella cartella del gioco.",
    L"Impossibile avviare il gioco. (errore %lu)",
    L"4:3 (originale)",
    L"21:9 (ultrawide)",
    L"Dimensione schermo di gioco",
    L"720p (come 0.7.1, consigliato)",
    L"900p",
    L"1080p",
    L"Dimensione finestra (interfaccia più piccola)",
},
};
static int g_lang = L_EN;
static const WCHAR *Tr(int id) { return kStr[g_lang][id]; }
static int DefaultLanguage(void) {
    unsigned short id = GetUserDefaultUILanguage();
    int pri = id & 0x3FF, sub = id >> 10;
    switch (pri) {
    case 0x12: return L_KO;
    case 0x11: return L_JA;
    case 0x04: return (sub == 1 || sub == 3 || sub == 5) ? L_ZHT : L_ZHS;
    case 0x07: return L_DE;
    case 0x0C: return L_FR;
    case 0x0A: return L_ES;
    case 0x19: return L_RU;
    case 0x16: return L_PT;
    case 0x15: return L_PL;
    case 0x10: return L_IT;
    }
    return L_EN;
}

/* ---------------------------------------------------------------- helpers */
static void PathJoin(WCHAR *out, const WCHAR *name) { lstrcpyW(out, g_dir); lstrcatW(out, name); }
static int Exists(const WCHAR *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_ATTR && !(a & 0x10); }
static void SetGameDir(const WCHAR *dir) {
    lstrcpyW(g_dir, dir);
    int n = lstrlenW(g_dir);
    if (n && g_dir[n - 1] != '\\') { g_dir[n] = '\\'; g_dir[n + 1] = 0; }
    PathJoin(g_ini, L"dkreign_Advanced.ini");
    PathJoin(g_log, L"DarkReign_Launcher.log");
    PathJoin(g_gameExe, L"dkreign_Advanced.exe");
    if (!Exists(g_gameExe)) {
        WCHAR alt[MAX_PATH];
        PathJoin(alt, L"dkreign-re.exe");
        if (Exists(alt)) lstrcpyW(g_gameExe, alt);
    }
}
static int S(int v) { return MulDiv(v, g_dpi, 96); }
static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void Log(const WCHAR *fmt, ...) {
    static WCHAR line[1024], msg[900];
    static char utf8[3072];
    SYSTEMTIME t;
    va_list ap;
    if (!g_logOn) return;
    va_start(ap, fmt);
    wvsprintfW(msg, fmt, ap);
    va_end(ap);
    GetLocalTime(&t);
    wsprintfW(line, L"%04d-%02d-%02d %02d:%02d:%02d %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, msg);
    int n = WideCharToMultiByte(65001, 0, line, -1, utf8, sizeof utf8, NULL, NULL);
    HANDLE h = CreateFileW(g_log, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0x80, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    SetFilePointer(h, 0, NULL, 2);
    if (n > 1) WriteFile(h, utf8, n - 1, &w, NULL);
    CloseHandle(h);
}

static void ErrorBox(HWND owner, const WCHAR *msg) {
    Log(L"error: %s", msg);
    MessageBoxW(owner, msg, Tr(S_TITLE), 0x10 | 0x10000);
}

static int GameRunning(void) {
    HANDLE snap = CreateToolhelp32Snapshot(2, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    int found = 0;
    if (Process32FirstW(snap, &pe)) do {
        if (!lstrcmpiW(pe.szExeFile, L"dkreign_Advanced.exe") || !lstrcmpiW(pe.szExeFile, L"dkreign-re.exe")) found = 1;
    } while (!found && Process32NextW(snap, &pe));
    CloseHandle(snap);
    return found;
}

static unsigned int g_crcTable[256];
static void CrcInit(void) {
    for (unsigned int i = 0; i < 256; i++) {
        unsigned int c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crcTable[i] = c;
    }
}
static unsigned int CrcUpdate(unsigned int crc, const BYTE *p, DWORD n) {
    while (n--) crc = g_crcTable[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return crc;
}
static int FileIs(const WCHAR *path, DWORD size, unsigned int crc) {
    static BYTE buf[65536];
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0x80, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (GetFileSize(h, NULL) != size) { CloseHandle(h); return 0; }
    unsigned int c = 0xFFFFFFFFu;
    DWORD r;
    while (ReadFile(h, buf, sizeof buf, &r, NULL) && r) c = CrcUpdate(c, buf, r);
    CloseHandle(h);
    return (c ^ 0xFFFFFFFFu) == crc;
}
static void *Alloc(DWORD n) { return HeapAlloc(GetProcessHeap(), 0, n); }
static void Free(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

/* ---------------------------------------------------------------- resolutions */
typedef struct { int w, h; } Res;
typedef struct { const WCHAR *name; const Res *list; int count; } Ratio;
static const Res k43[] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 960}, {1440, 1080}, {1600, 1200},
                          {1920, 1440}, {2048, 1536}, {2560, 1920}, {2880, 2160}};
static const Res k54[] = {{1280, 1024}, {1800, 1440}, {2560, 2048}};
static const Res k1610[] = {{1280, 800}, {1440, 900}, {1680, 1050}, {1920, 1200}, {2560, 1600}, {2880, 1800}};
static const Res k169[] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800}, {3840, 2160}};
static const Res k219[] = {{2560, 1080}, {3440, 1440}};
#define N(a) ((int)(sizeof a / sizeof a[0]))
static const Ratio kRatios[] = {
    {L"4:3", k43, N(k43)}, {L"5:4", k54, N(k54)}, {L"16:10", k1610, N(k1610)}, {L"16:9", k169, N(k169)}, {L"21:9", k219, N(k219)},
};
#define RATIO_COUNT N(kRatios)
static int g_workW = 1920, g_workH = 1080;
static int Fits(const Res *r) { return r->w <= g_workW && r->h + 60 <= g_workH; }
static int VisibleRes(int ratio, int *out) {
    int n = 0;
    const Ratio *r = &kRatios[ratio];
    for (int i = 0; i < r->count; i++)
        if (Fits(&r->list[i]) || i == 0) out[n++] = i;
    return n;
}
static int FindRatio(int w, int h) {
    for (int r = 0; r < RATIO_COUNT; r++)
        for (int i = 0; i < kRatios[r].count; i++)
            if (kRatios[r].list[i].w == w && kRatios[r].list[i].h == h) return r;
    return 3;
}

/* ---------------------------------------------------------------- settings (dkreign_Advanced.ini) */
static int IniInt(const WCHAR *sec, const WCHAR *key, int fallback) { return (int)GetPrivateProfileIntW(sec, key, fallback, g_ini); }
static void IniSetInt(const WCHAR *sec, const WCHAR *key, int v) {
    WCHAR b[16];
    wsprintfW(b, L"%d", v);
    WritePrivateProfileStringW(sec, key, b, g_ini);
}
static const WCHAR *kGameLangCode[7] = {L"en", L"de", L"fr", L"es", L"it", L"pt", L"ko"};

static void LoadSettings(Settings *s) {
    s->gameLang = Clamp(IniInt(L"Launcher", L"GameLanguage", 0), 0, 6);
    s->mode = IniInt(L"Window", L"Fullscreen", 0) ? 1 : 0;
    int w = IniInt(L"Window", L"Width", -1), h = IniInt(L"Window", L"Height", -1);
    if (w < 640 || h < 480) {   /* first run: the biggest 16:9 size that fits */
        int vis[16], n = VisibleRes(3, vis);
        w = k169[vis[n - 1]].w; h = k169[vis[n - 1]].h;
    }
    s->width = Clamp(w, 640, 7680); s->height = Clamp(h, 480, 4320);
    s->ratio = Clamp(IniInt(L"Launcher", L"Ratio", FindRatio(s->width, s->height)), 0, RATIO_COUNT - 1);
    s->filter = Clamp(IniInt(L"Display", L"Filter", 4), 0, 4);
    s->mouse = IniInt(L"Controls", L"Scheme", 1) ? 0 : 1;
    s->fog = IniInt(L"Display", L"SmoothFog", 1) != 0;
    s->tabs = IniInt(L"Display", L"AdvancedTabs", 1) != 0;
    s->skip = IniInt(L"Launcher", L"SkipDialog", 0) != 0;
    {
        int h = IniInt(L"Display", L"GameHeight", 720), i;
        s->gameSize = 0;
        for (i = 0; i < 4; i++) if (kGameHeights[i] == h) s->gameSize = i;
    }
    int lang = IniInt(L"Launcher", L"Language", -1);
    g_lang = (lang >= 0 && lang < L_COUNT) ? lang : DefaultLanguage();
}

static void SaveSettings(const Settings *s) {
    IniSetInt(L"Launcher", L"GameLanguage", s->gameLang);
    WritePrivateProfileStringW(L"Game", L"Language", kGameLangCode[s->gameLang], g_ini);
    IniSetInt(L"Launcher", L"Ratio", s->ratio);
    IniSetInt(L"Launcher", L"SkipDialog", s->skip);
    IniSetInt(L"Launcher", L"Language", g_lang);
    IniSetInt(L"Window", L"Fullscreen", s->mode);
    if (IniInt(L"Window", L"Width", -1) != s->width || IniInt(L"Window", L"Height", -1) != s->height) {
        IniSetInt(L"Window", L"Width", s->width);
        IniSetInt(L"Window", L"Height", s->height);
        IniSetInt(L"Window", L"Maximized", 0);
    }
    IniSetInt(L"Display", L"Filter", s->filter);
    IniSetInt(L"Display", L"SmoothFog", s->fog);
    IniSetInt(L"Display", L"AdvancedTabs", s->tabs);
    IniSetInt(L"Display", L"GameHeight", kGameHeights[s->gameSize]);
    IniSetInt(L"Controls", L"Scheme", s->mouse ? 0 : 1);
}

/* ---------------------------------------------------------------- in-game language (from the 0.x launcher) */
#define GL_COUNT 7
#define GL_KO 6
static const WCHAR *kGameLangName[GL_COUNT] = {
    L"English", L"Deutsch", L"Français", L"Español", L"Italiano", L"Português (BR)", L"한국어",
};
#define LOC_FILES 4
static const WCHAR *kLocFile[LOC_FILES] = {
    L"dark\\local\\MLSTRING.CFG", L"dark\\local\\MlstrnEx.cfg",
    L"dark\\local\\MlstrnEx\\main\\MlstrnEx.cfg", L"dark\\local\\MlstrnEx\\addon\\MlstrnEx.cfg",
};
static const DWORD kLocSize[LOC_FILES] = {115436, 28723, 28632, 28642};
static const unsigned kLocCrc[LOC_FILES] = {0xB2BE1DC0u, 0xA73F2F84u, 0x562BF130u, 0x25A5F264u};

#define MAX_LOC 2400
static const BYTE *g_keyData, *g_trData;
static DWORD g_keySize, g_trSize;
static int g_locCount;
static DWORD g_kOff[MAX_LOC], g_kLen[MAX_LOC], g_eOff[MAX_LOC], g_eLen[MAX_LOC], g_tOff[MAX_LOC], g_tLen[MAX_LOC];

static const BYTE *Resource(int id, DWORD *size) {
    HRSRC r = FindResourceW(NULL, (const WCHAR *)(LONG)id, (const WCHAR *)10);
    if (!r) return NULL;
    *size = SizeofResource(NULL, r);
    return LockResource(LoadResource(NULL, r));
}

static int LoadLangTables(int lang) {
    g_keyData = Resource(200, &g_keySize);
    g_trData = Resource(200 + lang, &g_trSize);
    if (!g_keyData || !g_trData) return 0;
    int n = 0;
    DWORD p = 0;
    while (p < g_keySize && n < MAX_LOC) {
        DWORD s = p;
        while (p < g_keySize && g_keyData[p] != 1) p++;
        g_kOff[n] = s; g_kLen[n] = p - s; p++;
        s = p;
        while (p < g_keySize && g_keyData[p] != '\n') p++;
        g_eOff[n] = s; g_eLen[n] = p - s; p++;
        n++;
    }
    int m = 0;
    p = 0;
    while (p < g_trSize && m < n) {
        DWORD s = p;
        while (p < g_trSize && g_trData[p] != '\n') p++;
        g_tOff[m] = s; g_tLen[m] = p - s; p++;
        m++;
    }
    g_locCount = m == n ? n : 0;
    return g_locCount > 0;
}

static int CmpBytes(const BYTE *a, DWORD al, const BYTE *b, DWORD bl) {
    DWORD n = al < bl ? al : bl;
    for (DWORD i = 0; i < n; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return al == bl ? 0 : (al < bl ? -1 : 1);
}

/* index of (key, english) or -1 */
static int FindLoc(const BYTE *k, DWORD kl, const BYTE *e, DWORD el) {
    int lo = 0, hi = g_locCount - 1, hit = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = CmpBytes(g_keyData + g_kOff[mid], g_kLen[mid], k, kl);
        if (c == 0) { hit = mid; break; }
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    if (hit < 0) return -1;
    while (hit > 0 && CmpBytes(g_keyData + g_kOff[hit - 1], g_kLen[hit - 1], k, kl) == 0) hit--;
    for (; hit < g_locCount && CmpBytes(g_keyData + g_kOff[hit], g_kLen[hit], k, kl) == 0; hit++)
        if (CmpBytes(g_keyData + g_eOff[hit], g_eLen[hit], e, el) == 0) return hit;
    return -1;
}

static BYTE *ReadAll(const WCHAR *path, DWORD *size) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0x80, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(h, NULL), r = 0;
    BYTE *b = n < 8000000 ? Alloc(n + 1) : NULL;
    if (b && !(ReadFile(h, b, n, &r, NULL) && r == n)) { Free(b); b = NULL; }
    CloseHandle(h);
    if (b) *size = n;
    return b;
}

static void MakeDirsFor(WCHAR *path) {
    for (int k = lstrlenW(g_dir); path[k]; k++)
        if (path[k] == '\\') { path[k] = 0; CreateDirectoryW(path, NULL); path[k] = '\\'; }
}

static int WriteAll(WCHAR *path, const BYTE *b, DWORD n) {
    WCHAR tmp[MAX_PATH];
    MakeDirsFor(path);
    lstrcpyW(tmp, path); lstrcatW(tmp, L".tmp");
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0x80, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD w = 0;
    BOOL ok = WriteFile(h, b, n, &w, NULL) && w == n;
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp, path, 1)) { DeleteFileW(tmp); return 0; }
    return 1;
}

/* translate one original file; returns new buffer */
static BYTE *Localize(const BYTE *in, DWORD n, DWORD *outSize) {
    BYTE *out = Alloc(n * 2 + 65536);
    if (!out) return NULL;
    DWORD o = 0, p = 0;
    while (p < n) {
        DWORD ls = p, le = p;
        while (le < n && in[le] != '\n') le++;
        DWORD q = ls;
        while (q < le && (in[q] == ' ' || in[q] == '\t')) q++;
        int done = 0;
        if (le - q > 8 && in[q] == '#' && in[q + 1] == 'd' && in[q + 2] == 'e' && in[q + 3] == 'f' && in[q + 4] == 'i' &&
            in[q + 5] == 'n' && in[q + 6] == 'e' && (in[q + 7] == ' ' || in[q + 7] == '\t')) {
            q += 7;
            while (q < le && (in[q] == ' ' || in[q] == '\t')) q++;
            DWORD ks = q;
            while (q < le && (in[q] == '_' || (in[q] >= '0' && in[q] <= '9') || ((in[q] | 32) >= 'a' && (in[q] | 32) <= 'z'))) q++;
            DWORD kl = q - ks;
            while (q < le && (in[q] == ' ' || in[q] == '\t')) q++;
            if (kl && q < le && in[q] == '"') {
                DWORD vs = q + 1, ve = vs;
                while (ve < le && in[ve] != '"') ve += (in[ve] == '\\' && ve + 1 < le) ? 2 : 1;
                if (ve < le) {
                    int idx = FindLoc(in + ks, kl, in + vs, ve - vs);
                    if (idx >= 0) {
                        memcpy(out + o, in + ls, vs - ls); o += vs - ls;
                        memcpy(out + o, g_trData + g_tOff[idx], g_tLen[idx]); o += g_tLen[idx];
                        DWORD rest = (le < n ? le + 1 : le) - ve;
                        memcpy(out + o, in + ve, rest); o += rest;
                        done = 1;
                    }
                }
            }
        }
        if (!done) { DWORD len = (le < n ? le + 1 : le) - ls; memcpy(out + o, in + ls, len); o += len; }
        p = le < n ? le + 1 : le;
    }
    *outSize = o;
    return out;
}

/* DBCS font colours the GOG MlstrnEx.cfg lacks (in-game, multiplayer menu, map editor) */
static const char kKoExtraCfg[] =
    "\r\n// Korean (DBCS) font colours - added by launcher\r\n"
    "#define IGI_FNT_WHITE_COLOUR \"\\054\"\r\n"
    "#define IGI_FNT_TEAM_COLOUR \"\\038\"\r\n"
    "#define MM_FONT_0_COLOUR \"\\101\"\r\n"
    "#define MM_FONT_1_COLOUR \"\\106\"\r\n"
    "#define MM_FONT_2_COLOUR \"\\098\"\r\n"
    "#define MM_FONT_3_COLOUR \"\\105\"\r\n"
    "#define MM_FONT_4_COLOUR \"\\118\"\r\n"
    "#define MM_FONT_5_COLOUR \"\\038\"\r\n"
    "#define MM_FONT_6_COLOUR \"\\115\"\r\n"
    "#define MM_FONT_7_COLOUR \"\\109\"\r\n"
    "#define MM_FONT_8_COLOUR \"\\104\"\r\n"
    "#define ME_FONT_0_COLOUR \"\\002\"\r\n"
    "#define ME_FONT_1_COLOUR \"\\054\"\r\n"
    "#define ME_FONT_2_COLOUR \"\\006\"\r\n"
    "#define ME_FONT_3_COLOUR \"\\090\"\r\n";

static void ApplyTextFiles(int lang);
static void ApplyKoreanFont(int on);
static void ApplyKoreanArt(int on);
/* make dark\local match the chosen game language; originals are kept in lang\en\ */
static void ApplyGameLanguage(int lang) {
    if (lang < 0 || lang >= GL_COUNT) lang = 0;
    ApplyKoreanFont(lang == GL_KO);
    ApplyKoreanArt(lang == GL_KO);
    ApplyTextFiles(lang);
    if (lang > 0 && !LoadLangTables(lang)) { Log(L"게임 언어 표를 읽지 못함"); return; }
    for (int i = 0; i < LOC_FILES; i++) {
        WCHAR cur[MAX_PATH], bak[MAX_PATH], rel[MAX_PATH];
        PathJoin(cur, kLocFile[i]);
        lstrcpyW(rel, L"lang\\en\\"); lstrcatW(rel, kLocFile[i]);
        PathJoin(bak, rel);
        if (!FileIs(bak, kLocSize[i], kLocCrc[i])) {
            if (!FileIs(cur, kLocSize[i], kLocCrc[i])) { Log(L"원본 언어 파일 없음: %s", kLocFile[i]); continue; }
            MakeDirsFor(bak);
            if (!CopyFileW(cur, bak, FALSE)) continue;
        }
        DWORD n = 0, cn = 0, wn = 0;
        BYTE *orig = ReadAll(bak, &n);
        if (!orig) continue;
        BYTE *want = lang ? Localize(orig, n, &wn) : orig;
        if (!lang) wn = n;
        if (want && lang == GL_KO && i > 0) {
            DWORD el = sizeof(kKoExtraCfg) - 1;
            memcpy(want + wn, kKoExtraCfg, el); wn += el;
        }
        BYTE *now = ReadAll(cur, &cn);
        if (want && !(now && CmpBytes(now, cn, want, wn) == 0)) {
            if (WriteAll(cur, want, wn)) Log(L"게임 언어 적용: %s -> %s", kLocFile[i], kGameLangName[lang]);
        }
        Free(now);
        if (want != orig) Free(want);
        Free(orig);
    }
}

/* ---------------------------------------------------------------- briefings / archive / help (whole-file replacement) */
static DWORD RdU32(const BYTE *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((DWORD)p[3] << 24); }

static void ApplyTextFiles(int lang) {
    DWORD ms = 0, ds = 0;
    const BYTE *man = Resource(220, &ms);
    const BYTE *dat = lang ? Resource(220 + lang, &ds) : NULL;
    if (!man || (lang && !dat)) { Log(L"텍스트 번역 리소스 없음"); return; }
    DWORD mp = 0, dp = 0;
    int changed = 0, skipped = 0;
    while (mp + 2 <= ms) {
        DWORD pl = man[mp] | (man[mp + 1] << 8); mp += 2;
        if (mp + pl + 8 > ms || pl >= MAX_PATH - 16) break;
        WCHAR relp[MAX_PATH], cur[MAX_PATH], bak[MAX_PATH], tmp[MAX_PATH];
        for (DWORD k = 0; k < pl; k++) relp[k] = man[mp + k];
        relp[pl] = 0; mp += pl;
        DWORD osz = RdU32(man + mp), ocrc = RdU32(man + mp + 4); mp += 8;
        const BYTE *tr = NULL; DWORD tl = 0;
        if (lang) {
            if (dp + 4 > ds) break;
            tl = RdU32(dat + dp); dp += 4;
            if (dp + tl > ds) break;
            tr = dat + dp; dp += tl;
        }
        PathJoin(cur, relp);
        lstrcpyW(tmp, L"lang\\en\\"); lstrcatW(tmp, relp);
        PathJoin(bak, tmp);
        if (!FileIs(bak, osz, ocrc)) {
            if (!FileIs(cur, osz, ocrc)) { skipped++; continue; }
            MakeDirsFor(bak);
            if (!CopyFileW(cur, bak, FALSE)) { skipped++; continue; }
        }
        BYTE *orig = NULL; DWORD on = 0;
        const BYTE *want = tr; DWORD wn = tl;
        if (!lang) { orig = ReadAll(bak, &on); want = orig; wn = on; }
        if (!want) { skipped++; continue; }
        DWORD cn = 0;
        BYTE *now = ReadAll(cur, &cn);
        if (!(now && CmpBytes(now, cn, want, wn) == 0)) {
            if (WriteAll(cur, want, wn)) changed++; else skipped++;
        }
        Free(now);
        Free(orig);
    }
    Log(L"브리핑/자료실 텍스트: %d개 변경, %d개 건너뜀 (%s)", changed, skipped, kGameLangName[lang]);
}

/* Korean uses the engine's built-in double-byte (Japanese) text mode, switched on by dark\graphics\font12.fnj */
static const WCHAR *kKoFile[2] = {L"dark\\graphics\\font12.fnj", L"dark\\graphics\\fontdigi.pcx"};
static void ApplyKoreanFont(int on) {
    for (int i = 0; i < 2; i++) {
        DWORD rs = 0;
        const BYTE *res = Resource(230 + i, &rs);
        WCHAR path[MAX_PATH];
        PathJoin(path, kKoFile[i]);
        DWORD n = 0;
        BYTE *now = ReadAll(path, &n);
        if (on) {
            if (res && !(now && CmpBytes(now, n, res, rs) == 0)) {
                if (WriteAll(path, res, rs)) Log(L"한국어 글꼴 설치: %s", kKoFile[i]);
            }
        } else if (now) {
            /* remove only our own file (or any font12.fnj, which would force double-byte mode) */
            if ((res && CmpBytes(now, n, res, rs) == 0) || i == 0) {
                if (DeleteFileW(path)) Log(L"한국어 글꼴 제거: %s", kKoFile[i]);
            }
        }
        Free(now);
    }
}

/* Korean button art: byte runs (old, new) applied to the user's own graphics files.
   Resource 240: u32 count; per file: u16 len, path, u32 size, u32 crcOld, u32 crcNew, u32 runs,
   runs: u32 off, u16 len, old[len], new[len]. Switching back restores the old bytes. */
static void ApplyKoreanArt(int on) {
    DWORD rs = 0;
    const BYTE *r = Resource(240, &rs);
    if (!r || rs < 4) return;
    DWORD files = RdU32(r), p = 4;
    for (DWORD f = 0; f < files && p + 2 <= rs; f++) {
        DWORD pl = r[p] | (r[p + 1] << 8); p += 2;
        WCHAR rel[MAX_PATH], path[MAX_PATH];
        DWORD k;
        for (k = 0; k < pl && k < MAX_PATH - 1; k++) rel[k] = r[p + k];
        rel[k] = 0; p += pl;
        DWORD size = RdU32(r + p), crcOld = RdU32(r + p + 4), crcNew = RdU32(r + p + 8), nr = RdU32(r + p + 12);
        p += 16;
        DWORD start = p;
        for (DWORD i = 0; i < nr; i++) { DWORD l = r[p + 4] | (r[p + 5] << 8); p += 6 + 2 * l; }
        PathJoin(path, rel);
        unsigned want = on ? crcNew : crcOld, have = on ? crcOld : crcNew;
        if (FileIs(path, size, want)) continue;
        WCHAR bak[MAX_PATH], brel[MAX_PATH];
        lstrcpyW(brel, L"lang\\en\\"); lstrcatW(brel, rel);
        PathJoin(bak, brel);
        if (FileIs(path, size, crcOld) && !FileIs(bak, size, crcOld)) { MakeDirsFor(bak); CopyFileW(path, bak, FALSE); }
        if (!FileIs(path, size, have)) {
            /* an older Korean version (or other change): start again from the saved original */
            if (FileIs(bak, size, crcOld) && CopyFileW(bak, path, FALSE)) {
                if (!on) { Log(L"버튼 그림 원래대로: %s", rel); continue; }
            } else { Log(L"그림 파일이 원본과 달라 건너뜀: %s", rel); continue; }
        }
        DWORD n = 0;
        BYTE *b = ReadAll(path, &n);
        if (!b) continue;
        DWORD q = start;
        for (DWORD i = 0; i < nr; i++) {
            DWORD o = RdU32(r + q), l = r[q + 4] | (r[q + 5] << 8);
            if (o + l <= n) memcpy(b + o, r + q + 6 + (on ? l : 0), l);
            q += 6 + 2 * l;
        }
        if (WriteAll(path, b, n)) Log(on ? L"한국어 버튼 그림 적용: %s" : L"버튼 그림 원래대로: %s", rel);
        Free(b);
    }
}

/* ---------------------------------------------------------------- window */
#define C_BG RGB(20, 22, 25)
#define C_CTRL RGB(36, 39, 44)
#define C_CTRL_DIS RGB(30, 32, 36)
#define C_BORD RGB(62, 67, 74)
#define C_BORD_DIS RGB(48, 51, 56)
#define C_TXT RGB(230, 230, 230)
#define C_SUB RGB(150, 156, 163)
#define C_DIS RGB(98, 102, 108)
#define C_ACC RGB(204, 104, 48)
#define C_ACC_DOWN RGB(168, 84, 38)
#define C_LISTSEL RGB(110, 58, 30)
#define C_TITLE RGB(236, 222, 206)

static HDC g_cache;
static int g_cw, g_ch;
static HBRUSH g_brCtrl, g_brCtrlDis;
static int g_check[CHECK_LAST - CHECK_FIRST + 1];
static int g_vis[16], g_visCount;
static BOOL(WINAPI *g_allowDark)(HWND, BOOL);
static void ApplyLanguage(void);

static RECT LR(int x, int y, int w, int h) { RECT r = {S(x), S(y), S(x + w), S(y + h)}; return r; }
static void RRect(HDC dc, RECT r, COLORREF fill, COLORREF border, int radius) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(0, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(radius), S(radius));
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(p);
}
static void Text(HDC dc, const WCHAR *t, RECT r, COLORREF c, HFONT f, UINT flags) {
    SetBkMode(dc, 1);
    SetTextColor(dc, c);
    HGDIOBJ of = SelectObject(dc, f);
    DrawTextW(dc, t, -1, &r, flags);
    SelectObject(dc, of);
}
static HWND Item(int id) { return GetDlgItem(g_wnd, id); }
static int Sel(int id) { return (int)SendMessageW(Item(id), 0x147, 0, 0); }
static void SetSel(int id, int i) { SendMessageW(Item(id), 0x14E, i, 0); }
static void AddItem(int id, const WCHAR *t) { SendMessageW(Item(id), 0x143, 0, (LPARAM)t); }
static void Clear(int id) { SendMessageW(Item(id), 0x14B, 0, 0); }
static int IsWin(void) { return Sel(ID_MODE) == 0; }

static HWND Ctl(const WCHAR *cls, const WCHAR *text, DWORD style, RECT r, int id) {
    return CreateWindowExW(0, cls, text, 0x40000000 | 0x10000000 | style, r.left, r.top, r.right - r.left, r.bottom - r.top,
                           g_wnd, (HMENU)(LONG)id, g_inst, NULL);
}
static HWND Combo(int y, int id) {
    HWND c = Ctl(L"COMBOBOX", L"", 3 | 0x10 | 0x200 | 0x10000 | 0x200000, LR(150, y, 306, 330), id);
    if (g_allowDark) g_allowDark(c, TRUE);
    SetWindowTheme(c, L"DarkMode_CFD", NULL);
    return c;
}

static void CurrentSize(int *w, int *h) {
    int r = Sel(ID_RATIO), i = Sel(ID_SIZE);
    if (r < 0 || r >= RATIO_COUNT || i < 0 || i >= g_visCount) { *w = g_s.width; *h = g_s.height; return; }
    *w = kRatios[r].list[g_vis[i]].w; *h = kRatios[r].list[g_vis[i]].h;
}
static void FillSizes(int keepW, int keepH) {
    int r = Sel(ID_RATIO);
    if (r < 0 || r >= RATIO_COUNT) r = 3;
    g_visCount = VisibleRes(r, g_vis);
    Clear(ID_SIZE);
    int best = g_visCount - 1;
    for (int i = 0; i < g_visCount; i++) {
        WCHAR b[32];
        const Res *res = &kRatios[r].list[g_vis[i]];
        wsprintfW(b, L"%d × %d", res->w, res->h);
        AddItem(ID_SIZE, b);
        if (res->w == keepW && res->h == keepH) best = i;
    }
    SetSel(ID_SIZE, best);
}
static void UpdateControls(void) {
    int win = IsWin();
    EnableWindow(Item(ID_RATIO), win);
    EnableWindow(Item(ID_SIZE), win);
    InvalidateRect(g_wnd, NULL, FALSE);
}
static void ReadDialog(Settings *s) {
    s->gameLang = Clamp(Sel(ID_GAMELANG), 0, GL_COUNT - 1);
    s->mode = Sel(ID_MODE) == 1;
    s->ratio = Clamp(Sel(ID_RATIO), 0, RATIO_COUNT - 1);
    CurrentSize(&s->width, &s->height);
    s->filter = 4 - Clamp(Sel(ID_FILTER), 0, 4);   /* the list shows xBR first */
    s->mouse = Clamp(Sel(ID_MOUSE), 0, 1);
    s->fog = g_check[ID_FOG - CHECK_FIRST];
    s->tabs = g_check[ID_TABS - CHECK_FIRST];
    s->skip = g_check[ID_SKIP - CHECK_FIRST];
    s->gameSize = Clamp(Sel(ID_GAMESIZE), 0, 3);
}

static BYTE *LoadPcx(const WCHAR *path, int *w, int *h, BYTE *pal) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0x80, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(f, NULL), r = 0;
    BYTE *file = (size > 900 && size < 4000000) ? Alloc(size) : NULL;
    if (file && !(ReadFile(f, file, size, &r, NULL) && r == size)) { Free(file); file = NULL; }
    CloseHandle(f);
    if (!file) return NULL;
    int ww = (file[8] | file[9] << 8) - (file[4] | file[5] << 8) + 1;
    int hh = (file[10] | file[11] << 8) - (file[6] | file[7] << 8) + 1;
    int bpl = file[66] | file[67] << 8;
    if (file[3] != 8 || file[65] != 1 || ww <= 0 || hh <= 0 || ww > 2048 || hh > 2048 || bpl < ww || file[size - 769] != 12) {
        Free(file); return NULL;
    }
    BYTE *pix = Alloc(ww * hh);
    if (!pix) { Free(file); return NULL; }
    DWORD p = 128;
    for (int y = 0; y < hh; y++) {
        int x = 0;
        while (x < bpl && p < size - 769) {
            BYTE b = file[p++], n = 1;
            if ((b & 0xC0) == 0xC0) { n = b & 0x3F; b = file[p++]; }
            while (n--) { if (x < ww) pix[y * ww + x] = b; x++; }
        }
    }
    memcpy(pal, file + size - 768, 768);
    Free(file);
    *w = ww; *h = hh;
    return pix;
}


static void BuildBackground(void) {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    g_cw = rc.right; g_ch = rc.bottom;
    HDC dc = GetDC(g_wnd);
    g_cache = CreateCompatibleDC(dc);
    ReleaseDC(g_wnd, dc);
    BITMAPINFOHEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.biSize = sizeof bi; bi.biWidth = g_cw; bi.biHeight = -g_ch; bi.biPlanes = 1; bi.biBitCount = 32;
    DWORD *px = NULL;
    HBITMAP dib = CreateDIBSection(g_cache, &bi, 0, (void **)&px, NULL, 0);
    if (!dib || !px) return;
    SelectObject(g_cache, dib);
    const int bgR = 20, bgG = 22, bgB = 25;
    WCHAR path[MAX_PATH];
    PathJoin(path, L"dark\\graphics\\INTFACE\\LOADDARK.PCX");
    BYTE pal[768];
    int aw = 0, ah = 0;
    BYTE *art = LoadPcx(path, &aw, &ah, pal);
    if (art && ah > 72) ah = ah * 408 / 480;
    for (int y = 0; y < g_ch; y++)
        for (int x = 0; x < g_cw; x++) {
            int r = bgR, g = bgG, b = bgB;
            if (art) {
                int inv = (ah << 16) / g_ch, invW = (aw << 16) / g_cw;
                if (invW < inv) inv = invW;
                int offx = (((aw << 16) / inv) - g_cw) / 2;
                int fx = (x + offx) * inv, fy = y * inv;
                int x0 = fx >> 16, y0 = fy >> 16, tx = (fx >> 8) & 255, ty = (fy >> 8) & 255;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                int x1 = x0 + 1 < aw ? x0 + 1 : aw - 1, y1 = y0 + 1 < ah ? y0 + 1 : ah - 1;
                if (x0 >= aw) x0 = aw - 1;
                if (y0 >= ah) y0 = ah - 1;
                const BYTE *c00 = pal + 3 * art[y0 * aw + x0], *c10 = pal + 3 * art[y0 * aw + x1];
                const BYTE *c01 = pal + 3 * art[y1 * aw + x0], *c11 = pal + 3 * art[y1 * aw + x1];
                int ch[3];
                for (int k = 0; k < 3; k++) {
                    int top = c00[k] * (256 - tx) + c10[k] * tx, bot = c01[k] * (256 - tx) + c11[k] * tx;
                    ch[k] = (top * (256 - ty) + bot * ty) >> 16;
                }
                int gray = (ch[0] * 299 + ch[1] * 587 + ch[2] * 114) / 1000;
                for (int k = 0; k < 3; k++) ch[k] = gray + (ch[k] - gray) * 8 / 10;
                r = (bgR * 64 + ch[0] * 36) / 100; g = (bgG * 64 + ch[1] * 36) / 100; b = (bgB * 64 + ch[2] * 36) / 100;
                int f = g_cw > 1 ? x * 256 / (g_cw - 1) : 256;
                r = (r * f + ((r * 65 + bgR * 35) / 100) * (256 - f)) >> 8;
                g = (g * f + ((g * 65 + bgG * 35) / 100) * (256 - f)) >> 8;
                b = (b * f + ((b * 65 + bgB * 35) / 100) * (256 - f)) >> 8;
            }
            px[y * g_cw + x] = (DWORD)(b | g << 8 | r << 16);
        }
    Free(art);
}

static void BlitBackground(HDC dc, HWND ctl, RECT r) {
    POINT p[2] = {{r.left, r.top}, {r.right, r.bottom}};
    MapWindowPoints(ctl, g_wnd, p, 2);
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, g_cache, p[0].x, p[0].y, 0xCC0020);
}

static void Paint(void) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(g_wnd, &ps);
    HDC buf = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, g_cw, g_ch);
    HGDIOBJ ob = SelectObject(buf, bmp);
    BitBlt(buf, 0, 0, g_cw, g_ch, g_cache, 0, 0, 0xCC0020);
    int win = IsWin();
    Text(buf, L"DARK REIGN", LR(24, 10, 300, 36), C_TITLE, g_titleFont, 0x20);
    Text(buf, VERSION_TEXT, LR(26, 44, 300, 18), C_SUB, g_smallFont, 0x20);
    Text(buf, Tr(S_GAMELANG), LR(24, 70, 122, 26), C_SUB, g_font, 0x8024);
    Text(buf, Tr(S_MODE), LR(24, 106, 122, 26), C_SUB, g_font, 0x8024);
    Text(buf, Tr(S_RATIO), LR(24, 142, 122, 26), win ? C_SUB : C_DIS, g_font, 0x8024);
    Text(buf, Tr(S_SIZE), LR(24, 178, 122, 26), win ? C_SUB : C_DIS, g_font, 0x8024);
    Text(buf, Tr(S_GAMESIZE), LR(24, 214, 122, 26), C_SUB, g_font, 0x8024);
    Text(buf, Tr(S_FILTER), LR(24, 250, 122, 26), C_SUB, g_font, 0x8024);
    Text(buf, Tr(S_MOUSE), LR(24, 286, 122, 26), C_SUB, g_font, 0x8024);
    Text(buf, Tr(S_SHIFT), LR(174, 396, 282, 26), C_SUB, g_smallFont, 0x10);
    HPEN sep = CreatePen(0, 1, RGB(44, 47, 52));
    HGDIOBJ osp = SelectObject(buf, sep);
    MoveToEx(buf, S(24), S(424), NULL); LineTo(buf, S(456), S(424));
    SelectObject(buf, osp); DeleteObject(sep);
    {   /* globe icon left of the launcher language box */
        HPEN gp = CreatePen(0, 1, C_SUB);
        HGDIOBJ og = SelectObject(buf, gp), obr = SelectObject(buf, GetStockObject(5));
        int cx = S(31), cy = S(447), r = S(7);
        Ellipse(buf, cx - r, cy - r, cx + r + 1, cy + r + 1);
        Ellipse(buf, cx - S(3), cy - r, cx + S(3) + 1, cy + r + 1);
        MoveToEx(buf, cx - r, cy, NULL); LineTo(buf, cx + r, cy);
        MoveToEx(buf, cx, cy - r, NULL); LineTo(buf, cx, cy + r);
        SelectObject(buf, og); SelectObject(buf, obr); DeleteObject(gp);
    }
    BitBlt(dc, 0, 0, g_cw, g_ch, buf, 0, 0, 0xCC0020);
    SelectObject(buf, ob);
    DeleteObject(bmp);
    DeleteDC(buf);
    EndPaint(g_wnd, &ps);
}

static void DrawCombo(DRAWITEMSTRUCT *d) {
    int field = (d->itemState & 0x1000) != 0, dis = (d->itemState & 4) != 0, sel = (d->itemState & 1) != 0;
    HBRUSH b = CreateSolidBrush(field ? (dis ? C_CTRL_DIS : C_CTRL) : (sel ? C_LISTSEL : C_CTRL));
    FillRect(d->hDC, &d->rcItem, b);
    DeleteObject(b);
    if ((int)d->itemID < 0) return;
    WCHAR t[96];
    t[0] = 0;
    if (SendMessageW(d->hwndItem, 0x149, d->itemID, 0) < 95) SendMessageW(d->hwndItem, 0x148, d->itemID, (LPARAM)t);
    RECT r = d->rcItem;
    r.left += S(6);
    Text(d->hDC, t, r, dis ? C_DIS : C_TXT, g_font, 0x8024);
}

static void DrawCheck(DRAWITEMSTRUCT *d) {
    int on = g_check[d->CtlID - CHECK_FIRST];
    int dis = (d->itemState & 4) != 0, focus = (d->itemState & 0x10) != 0;
    BlitBackground(d->hDC, d->hwndItem, d->rcItem);
    int cy = (d->rcItem.bottom - d->rcItem.top) / 2;
    RECT box = {0, cy - S(8), S(16), cy + S(8)};
    COLORREF fill = on ? (dis ? C_BORD_DIS : C_ACC) : (dis ? C_CTRL_DIS : C_CTRL);
    COLORREF bord = on ? fill : (focus ? C_ACC : (dis ? C_BORD_DIS : C_BORD));
    RRect(d->hDC, box, fill, bord, 3);
    if (on) {
        HPEN p = CreatePen(0, S(2), dis ? C_DIS : RGB(255, 255, 255));
        HGDIOBJ op = SelectObject(d->hDC, p);
        MoveToEx(d->hDC, S(4), cy, NULL);
        LineTo(d->hDC, S(7), cy + S(3));
        LineTo(d->hDC, S(12), cy - S(3));
        SelectObject(d->hDC, op);
        DeleteObject(p);
    }
    WCHAR t[160];
    GetWindowTextW(d->hwndItem, t, 160);
    RECT r = d->rcItem;
    r.left += S(24);
    Text(d->hDC, t, r, dis ? C_DIS : C_TXT, g_font, 0x8024);
}

static void DrawButton(DRAWITEMSTRUCT *d) {
    int primary = d->CtlID == 1, down = (d->itemState & 1) != 0, focus = (d->itemState & 0x10) != 0, dis = (d->itemState & 4) != 0;
    BlitBackground(d->hDC, d->hwndItem, d->rcItem);
    COLORREF fill = dis ? C_CTRL_DIS : primary ? (down ? C_ACC_DOWN : C_ACC) : (down ? C_BORD_DIS : C_CTRL);
    COLORREF bord = dis ? C_BORD_DIS : primary ? fill : (focus ? C_SUB : C_BORD);
    RRect(d->hDC, d->rcItem, fill, focus && primary && !dis ? RGB(240, 170, 120) : bord, 4);
    WCHAR t[64];
    GetWindowTextW(d->hwndItem, t, 64);
    Text(d->hDC, t, d->rcItem, dis ? C_DIS : primary ? RGB(255, 255, 255) : C_TXT, primary ? g_boldFont : g_font, 0x8025);
}

static LRESULT WINAPI WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case 0x14: return 1;                                   /* WM_ERASEBKGND */
    case 0x0F: Paint(); return 0;
    case 0x2C: {                                           /* WM_MEASUREITEM */
        MEASUREITEMSTRUCT *mi = (MEASUREITEMSTRUCT *)lp;
        if (mi->CtlType == 3) mi->itemHeight = mi->itemID == 0xFFFFFFFF ? S(20) : S(24);
        return 1;
    }
    case 0x2B: {                                           /* WM_DRAWITEM */
        DRAWITEMSTRUCT *d = (DRAWITEMSTRUCT *)lp;
        if (d->CtlType == 3) DrawCombo(d);
        else if (d->CtlID >= CHECK_FIRST && d->CtlID <= CHECK_LAST) DrawCheck(d);
        else DrawButton(d);
        return 1;
    }
    case 0x134:                                            /* WM_CTLCOLORLISTBOX */
        SetTextColor((HDC)wp, C_TXT); SetBkColor((HDC)wp, C_CTRL);
        return (LRESULT)g_brCtrl;
    case 0x111: {                                          /* WM_COMMAND */
        int id = wp & 0xFFFF, code = wp >> 16;
        if (id == 1) { ReadDialog(&g_s); g_dialogResult = 1; DestroyWindow(h); return 0; }
        if (id == 2) { g_dialogResult = 0; DestroyWindow(h); return 0; }
        if (id >= CHECK_FIRST && id <= CHECK_LAST && (code == 0 || code == 5)) {
            g_check[id - CHECK_FIRST] = !g_check[id - CHECK_FIRST];
            InvalidateRect((HWND)lp, NULL, FALSE);
            return 0;
        }
        if (code == 1 && id == ID_RATIO) {
            int w, hh;
            CurrentSize(&w, &hh);
            FillSizes(w, hh);
            return 0;
        }
        if (code == 1 && id == ID_LANG) {
            int nl = Sel(ID_LANG);
            if (nl >= 0 && nl < L_COUNT && nl != g_lang) {
                ReadDialog(&g_s);
                g_lang = nl;
                IniSetInt(L"Launcher", L"Language", g_lang);
                ApplyLanguage();
            }
            return 0;
        }
        if (code == 1 && id == ID_MODE) { UpdateControls(); return 0; }
        return 0;
    }
    case 0x10: g_dialogResult = 0; DestroyWindow(h); return 0;   /* WM_CLOSE */
    case 2: PostQuitMessage(0); return 0;                          /* WM_DESTROY */
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void InitDarkMode(void) {
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    int(WINAPI *setAppMode)(int) = GetProcAddress(ux, (const char *)135);
    g_allowDark = GetProcAddress(ux, (const char *)133);
    if (setAppMode) setAppMode(1);
}

static void DarkTitleBar(HWND w) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    long(WINAPI *set)(HWND, DWORD, const void *, DWORD) = GetProcAddress(dwm, "DwmSetWindowAttribute");
    BOOL on = TRUE;
    if (set && set(w, 20, &on, sizeof on) != 0) set(w, 19, &on, sizeof on);
    if (g_allowDark) g_allowDark(w, TRUE);
}

static void MakeFonts(void) {
    if (g_font) DeleteObject(g_font);
    if (g_smallFont) DeleteObject(g_smallFont);
    if (g_boldFont) DeleteObject(g_boldFont);
    const WCHAR *face = kLangFont[g_lang];
    g_font = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 5, 0, face);
    g_smallFont = CreateFontW(-MulDiv(8, g_dpi, 72), 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 5, 0, face);
    g_boldFont = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, 700, 0, 0, 0, 1, 0, 0, 5, 0, face);
}

/* (re)fills every control from g_s in the current launcher language */
static void ApplyLanguage(void) {
    static const int ids[] = {ID_GAMELANG, ID_MODE, ID_RATIO, ID_SIZE, ID_GAMESIZE, ID_FILTER, ID_MOUSE, ID_FOG, ID_TABS, ID_SKIP, ID_LANG, 1, 2};
    MakeFonts();
    for (int i = 0; i < N(ids); i++) SendMessageW(Item(ids[i]), 0x30, (WPARAM)g_font, 0);
    SetWindowTextW(g_wnd, Tr(S_TITLE));
    Clear(ID_GAMELANG);
    for (int i = 0; i < GL_COUNT; i++) AddItem(ID_GAMELANG, kGameLangName[i]);
    SetSel(ID_GAMELANG, g_s.gameLang);
    Clear(ID_MODE);
    AddItem(ID_MODE, Tr(S_WIN)); AddItem(ID_MODE, Tr(S_FULL));
    SetSel(ID_MODE, g_s.mode);
    Clear(ID_RATIO);
    for (int i = 0; i < RATIO_COUNT; i++) AddItem(ID_RATIO, i == 0 ? Tr(S_R43) : i == 4 ? Tr(S_R219) : kRatios[i].name);
    SetSel(ID_RATIO, g_s.ratio);
    FillSizes(g_s.width, g_s.height);
    Clear(ID_FILTER);
    AddItem(ID_FILTER, Tr(S_F_XBR)); AddItem(ID_FILTER, Tr(S_F_LANCZOS)); AddItem(ID_FILTER, Tr(S_F_CATMULL));
    AddItem(ID_FILTER, Tr(S_F_LINEAR)); AddItem(ID_FILTER, Tr(S_F_NEAREST));
    SetSel(ID_FILTER, 4 - g_s.filter);
    Clear(ID_MOUSE);
    AddItem(ID_MOUSE, Tr(S_M_SC)); AddItem(ID_MOUSE, Tr(S_M_ORIG));
    SetSel(ID_MOUSE, g_s.mouse);
    Clear(ID_GAMESIZE);
    AddItem(ID_GAMESIZE, Tr(S_GS_720)); AddItem(ID_GAMESIZE, Tr(S_GS_900));
    AddItem(ID_GAMESIZE, Tr(S_GS_1080)); AddItem(ID_GAMESIZE, Tr(S_GS_NATIVE));
    SetSel(ID_GAMESIZE, g_s.gameSize);
    SetWindowTextW(Item(ID_FOG), Tr(S_FOG));
    SetWindowTextW(Item(ID_TABS), Tr(S_TABS));
    SetWindowTextW(Item(ID_SKIP), Tr(S_SKIP));
    g_check[ID_FOG - CHECK_FIRST] = g_s.fog;
    g_check[ID_TABS - CHECK_FIRST] = g_s.tabs;
    g_check[ID_SKIP - CHECK_FIRST] = g_s.skip;
    SetWindowTextW(Item(2), Tr(S_CANCEL));
    SetWindowTextW(Item(1), Tr(S_PLAY));
    UpdateControls();
}

static int RunDialog(void) {
    static int registered;
    if (!registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc; wc.lpfnWndProc = WndProc; wc.hInstance = g_inst;
        wc.hIcon = LoadIconW(g_inst, (const WCHAR *)1); wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(NULL, (const WCHAR *)32512);
        wc.hbrBackground = NULL; wc.lpszClassName = L"DarkReignAdvancedLauncher";
        RegisterClassExW(&wc);
        g_brCtrl = CreateSolidBrush(C_CTRL);
        g_brCtrlDis = CreateSolidBrush(C_CTRL_DIS);
        registered = 1;
    }
    DWORD style = 0x00C00000 | 0x00080000 | 0x00020000 | 0x02000000;
    RECT r = {0, 0, S(480), S(474)};
    AdjustWindowRectEx(&r, style, FALSE, 0);
    RECT work;
    SystemParametersInfoW(0x30, 0, &work, 0);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    g_wnd = CreateWindowExW(0, L"DarkReignAdvancedLauncher", Tr(S_TITLE), style,
                            work.left + (work.right - work.left - ww) / 2, work.top + (work.bottom - work.top - wh) / 2,
                            ww, wh, NULL, NULL, g_inst, NULL);
    DarkTitleBar(g_wnd);
    BuildBackground();
    Combo(70, ID_GAMELANG);
    Combo(106, ID_MODE);
    Combo(142, ID_RATIO);
    Combo(178, ID_SIZE);
    Combo(214, ID_GAMESIZE);
    Combo(250, ID_FILTER);
    Combo(286, ID_MOUSE);
    Ctl(L"BUTTON", L"", 0xB | 0x10000, LR(150, 322, 306, 22), ID_FOG);
    Ctl(L"BUTTON", L"", 0xB | 0x10000, LR(150, 346, 306, 22), ID_TABS);
    Ctl(L"BUTTON", L"", 0xB | 0x10000, LR(150, 370, 306, 22), ID_SKIP);
    {
        HWND lc = Ctl(L"COMBOBOX", L"", 3 | 0x10 | 0x200 | 0x10000 | 0x200000, LR(44, 433, 150, 330), ID_LANG);
        if (g_allowDark) g_allowDark(lc, TRUE);
        SetWindowTheme(lc, L"DarkMode_CFD", NULL);
        for (int i = 0; i < L_COUNT; i++) AddItem(ID_LANG, kLangName[i]);
        SetSel(ID_LANG, g_lang);
    }
    Ctl(L"BUTTON", L"", 0xB | 0x10000, LR(236, 432, 100, 30), 2);
    Ctl(L"BUTTON", L"", 0xB | 0x10000, LR(344, 432, 112, 30), 1);
    ApplyLanguage();
    ShowWindow(g_wnd, 5);
    SetForegroundWindow(g_wnd);
    SetFocus(Item(1));
    g_dialogResult = 0;
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_wnd && IsDialogMessageW(g_wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_wnd = NULL;
    if (g_cache) { DeleteDC(g_cache); g_cache = NULL; }
    return g_dialogResult;
}

/* ---------------------------------------------------------------- run */
static int RunGame(DWORD *code) {
    static WCHAR cmd[2400];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    memset(&pi, 0, sizeof pi);
    lstrcpyW(cmd, L"\""); lstrcatW(cmd, g_gameExe); lstrcatW(cmd, L"\"");
    if (g_args[0]) { lstrcatW(cmd, L" "); lstrcatW(cmd, g_args); }
    if (!CreateProcessW(g_gameExe, cmd, NULL, NULL, FALSE, 0, NULL, g_dir, &si, &pi)) {
        WCHAR m[600];
        wsprintfW(m, Tr(E_START), GetLastError());
        ErrorBox(NULL, m);
        return 0;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 0xFFFFFFFF);
    GetExitCodeProcess(pi.hProcess, code);
    CloseHandle(pi.hProcess);
    Log(L"game ended: exit code 0x%08lX", *code);
    return 1;
}

static void SplitArgs(void) {
    const WCHAR *c = GetCommandLineW();
    if (*c == '"') { c++; while (*c && *c != '"') c++; if (*c) c++; }
    else while (*c && *c != ' ' && *c != '\t') c++;
    while (*c == ' ' || *c == '\t') c++;
    int n = 0;
    while (*c && n < 2047) g_args[n++] = *c++;
    g_args[n] = 0;
}

void WINAPI Entry(void) {
    g_inst = GetModuleHandleW(NULL);
    {
        WCHAR d[MAX_PATH];
        GetModuleFileNameW(NULL, d, MAX_PATH);
        int i = lstrlenW(d);
        while (i > 0 && d[i - 1] != '\\') i--;
        d[i] = 0;
        SetGameDir(d);
    }
    SplitArgs();
    INITCOMMONCONTROLSEX icc = {sizeof icc, 0x4000};
    InitCommonControlsEx(&icc);
    HDC dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, 90);
    ReleaseDC(NULL, dc);
    if (g_dpi < 96) g_dpi = 96;
    g_titleFont = CreateFontW(-MulDiv(20, g_dpi, 72), 0, 0, 0, 700, 0, 0, 0, 1, 0, 0, 5, 0, L"Malgun Gothic");
    RECT work;
    SystemParametersInfoW(0x30, 0, &work, 0);
    g_workW = work.right - work.left; g_workH = work.bottom - work.top;
    InitDarkMode();
    CrcInit();
    LoadSettings(&g_s);
    MakeFonts();
    if (!Exists(g_gameExe)) { ErrorBox(NULL, Tr(E_NOGAME)); ExitProcess(1); }
    int show = !g_s.skip || (GetAsyncKeyState(0x10) & 0x8000);
    if (show) {
        if (!RunDialog()) ExitProcess(0);
        SaveSettings(&g_s);
    }
    if (GameRunning()) { ErrorBox(NULL, Tr(E_RUNNING)); ExitProcess(1); }
    ApplyGameLanguage(g_s.gameLang);
    DWORD code = 0;
    ExitProcess(RunGame(&code) ? code : 1);
}
