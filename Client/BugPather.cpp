#include <windows.h>
#include <windowsx.h>
#include <vector>
#include <cmath>
#include <algorithm>
#include <random>
#include <objidl.h>
#include <gdiplus.h>
#include "UdpClient.h"
#include "NetworkClient.h"
#include "NetView.h"
#include "resource.h"
#pragma comment(lib, "gdiplus.lib")
using namespace Gdiplus;

#define M_PI 3.14159265358979323846

bool debug = false;

UdpClient g_udp;							// 로그인 성공(S2C_LOGIN_OK) 후 Start, S2C_UDP_OK 수신 시 OnUdpOk
const UINT_PTR TIMER_NET_INPUT = 20;		// 33ms마다 C2S_INPUT 송신

NetworkClient g_net;						// TCP. 접속 화면에서 Enter로 Connect
class SnapshotBuffer;
extern SnapshotBuffer g_snapshot;			// SnapshotBuffer.cpp에 있음
char g_serverIp[32] = "127.0.0.1";			// 접속 대화상자에서 입력
char g_nickname[16] = "";					// 접속 대화상자에서 입력 (Protocol.h NICKNAME_LEN)
bool g_connected = false;
const wchar_t* g_netStatus = L"서버 IP 입력 후 Enter";
int g_myId = -1;
bool g_mapSent = false;
int g_selectedMap = -1;						// 1P가 고른 맵 (-1: 아직 안 고름). 화면 표시용
const UINT_PTR TIMER_NET_RENDER = 21;
bool g_autoMove = false;// F2로 켜고 끔. 켜면 포커스와 상관없이 네모를 그리며 이동 입력을 보냄

enum GameState {
	GAME_START,
	GAME_MAP_SELECT,
	GAME_LOADING,
	GAME_PLAYING,
	GAME_PLAYING2
};

GameState currentState = GAME_START;
const int WINDOW_WIDTH = 800;
const int WINDOW_HEIGHT = 800;
const int MAP_WIDTH = 2400;
const int MAP_HEIGHT = 2400;
const int TILE_SIZE = 32;

Bitmap* backgroundImg = nullptr;
// 메뉴 배경 이미지 추가
Bitmap* menuBackgroundImg = nullptr;
// 맵 선택 미리보기, 엔딩 이미지 (WM_CREATE에서 한 번만 로드)
Image* mapPreviewImg1 = nullptr;
Image* mapPreviewImg2 = nullptr;
Image* endingImg = nullptr;

void DrawStartScreen(HDC hdc) {
	// === 메뉴 배경 이미지 출력 ===
	if (menuBackgroundImg) {
		Graphics graphics(hdc);
		graphics.DrawImage(menuBackgroundImg, 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT);
	}

	// 접속 화면 서버 IP와 상태
	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, RGB(255, 255, 255));
	HFONT font = CreateFont(28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
		DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
		DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
	HFONT oldFont = (HFONT)SelectObject(hdc, font);

	TextOutW(hdc, 250, 690, g_netStatus, lstrlenW(g_netStatus));

	SelectObject(hdc, oldFont);
	DeleteObject(font);
}


// IP·닉네임을 받아 connect와 로그인 패킷 전송까지 한다. 성공하면 IDOK로 닫힌다
INT_PTR CALLBACK ConnectDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
	switch (msg) {
	case WM_INITDIALOG:
		SetDlgItemTextA(hDlg, IDC_EDIT_IP, g_serverIp);
		SetDlgItemTextA(hDlg, IDC_EDIT_NICK, g_nickname);
		SendDlgItemMessage(hDlg, IDC_EDIT_NICK, EM_LIMITTEXT, sizeof(g_nickname) - 1, 0);
		return TRUE;

	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDOK:
			GetDlgItemTextA(hDlg, IDC_EDIT_IP, g_serverIp, sizeof(g_serverIp));
			GetDlgItemTextA(hDlg, IDC_EDIT_NICK, g_nickname, sizeof(g_nickname));
			if (g_nickname[0] == '\0') {
				SetDlgItemTextW(hDlg, IDC_STATIC_MSG, L"닉네임을 입력하세요");
				return TRUE;
			}
			if (!g_net.Connect(g_serverIp, GetParent(hDlg))) {	// 메시지는 메인 창으로 받는다
				SetDlgItemTextW(hDlg, IDC_STATIC_MSG, L"접속 실패: IP와 서버 실행 여부 확인");
				return TRUE;
			}
			// 로그인 응답이 대화상자가 닫히기 전에 올 수 있으니 상태를 먼저 바꾼다
			g_connected = true;
			g_netStatus = L"접속 성공, 로그인 중...";
			g_net.SendLogin(g_nickname);
			EndDialog(hDlg, IDOK);
			return TRUE;

		case IDCANCEL:
			EndDialog(hDlg, IDCANCEL);
			return TRUE;
		}
		break;
	}
	return FALSE;
}

void DrawMapSelectScreen(HDC hdc) {
	Image* mapPreview1 = mapPreviewImg1;
	Image* mapPreview2 = mapPreviewImg2;

	Graphics graphics(hdc);

	// 메뉴 배경
	if (menuBackgroundImg) {
		graphics.DrawImage(menuBackgroundImg, 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT);
	}

	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, RGB(255, 255, 255));

	HFONT font = CreateFont(28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
		DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
		CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
		DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
	HFONT oldFont = (HFONT)SelectObject(hdc, font);

	// 공통 설정
	const int buttonWidth = 600;
	const int buttonHeight = 150;
	const int imageSize = 125;
	const int textPadding = 20;
	const int textBoxHeight = 125;

	int startX = 100;
	int startY = 150;

	HBRUSH btnBrush = CreateSolidBrush(RGB(40, 40, 40));
	HBRUSH textBrush = CreateSolidBrush(RGB(60, 60, 60));

	// === 버튼 1 ===
	RECT button1 = { startX, startY, startX + buttonWidth, startY + buttonHeight };
	FillRect(hdc, &button1, btnBrush);

	if (mapPreview1) {
		graphics.DrawImage(mapPreview1, button1.left + 10, button1.top + 10, imageSize, imageSize);
	}

	RECT textBox1 = {
		button1.left + imageSize + textPadding,
		button1.top + (buttonHeight - textBoxHeight) / 2,
		button1.right - 10,
		button1.top + (buttonHeight + textBoxHeight) / 2
	};
	FillRect(hdc, &textBox1, textBrush);
	DrawText(hdc, L"   격자 맵 - 보유기믹 : 없음", -1, &textBox1, DT_VCENTER | DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

	// === 버튼 2 ===
	RECT button2 = { startX, startY + buttonHeight + 30, startX + buttonWidth, startY + 2 * buttonHeight + 30 };
	FillRect(hdc, &button2, btnBrush);

	if (mapPreview2) {
		graphics.DrawImage(mapPreview2, button2.left + 10, button2.top + 10, imageSize, imageSize);
	}

	RECT textBox2 = {
		button2.left + imageSize + textPadding,
		button2.top + (buttonHeight - textBoxHeight) / 2,
		button2.right - 10,
		button2.top + (buttonHeight + textBoxHeight) / 2
	};
	FillRect(hdc, &textBox2, textBrush);
	DrawText(hdc, L"   기믹 맵 - 보유기믹 : CD, Fan", -1, &textBox2, DT_VCENTER | DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

		// === 로비 정보 ===

	// 1P가 고른 맵에 노란 테두리
	if (g_selectedMap >= 0) {
		RECT sel = (g_selectedMap == 0) ? button1 : button2;
		HPEN pen = CreatePen(PS_SOLID, 4, RGB(255, 220, 0));
		HPEN oldPen = (HPEN)SelectObject(hdc, pen);
		HBRUSH oldBr = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
		Rectangle(hdc, sel.left, sel.top, sel.right, sel.bottom);
		SelectObject(hdc, oldBr);
		SelectObject(hdc, oldPen);
		DeleteObject(pen);
	}

	// 2P: 1P가 맵을 고르는 동안 화면 전체를 반투명 검정으로 덮고 가운데에 안내 문구
	if (g_myId == 1) {
		SolidBrush shade(Color(170, 0, 0, 0));	// 알파 170: 뒤 화면이 살짝 비침
		graphics.FillRectangle(&shade, 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT);

		SetTextColor(hdc, RGB(255, 255, 255));
		HFONT bigFont = CreateFont(48, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
			DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
			DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
		HFONT prevFont = (HFONT)SelectObject(hdc, bigFont);
		RECT mid = { 0, WINDOW_HEIGHT / 2 - 60, WINDOW_WIDTH, WINDOW_HEIGHT / 2 };
		DrawTextW(hdc, L"1P가 맵을 선택하는 중...", -1, &mid, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(hdc, prevFont);
		DeleteObject(bigFont);
	}


	// 정리
	DeleteObject(textBrush);
	DeleteObject(btnBrush);
	if (g_myId != 1)
		TextOutW(hdc, 100, 720, g_netStatus, lstrlenW(g_netStatus));
	SelectObject(hdc, oldFont);
	DeleteObject(font);
}

int playerLevel = 1;
int killCount = 0;
DWORD gameStartTime = 0;

// === GIF 애니메이션 구조체 및 전역 ===
struct GifSprite {
	Image* image = nullptr;
	UINT frameCount = 0;
	UINT frameIndex = 0;
	std::vector<UINT> delays;
	DWORD lastFrameTime = 0;

	void Load(const wchar_t* filename) {
		image = new Image(filename);
		frameCount = image->GetFrameCount(&FrameDimensionTime);
		UINT size = image->GetPropertyItemSize(PropertyTagFrameDelay);
		if (size) {
			PropertyItem* pItem = (PropertyItem*)malloc(size);
			if (image->GetPropertyItem(PropertyTagFrameDelay, size, pItem) == Ok) {
				UINT* delays_ = (UINT*)pItem->value;
				for (UINT i = 0; i < frameCount; ++i)
					delays.push_back(delays_[i] * 10); // 1/100초 → ms
			}
			free(pItem);
		}
		lastFrameTime = GetTickCount();
	}

	void NextFrame() {
		if (!image || frameCount <= 1) return;
		DWORD now = GetTickCount();
		if (now - lastFrameTime >= delays[frameIndex]) {
			frameIndex = (frameIndex + 1) % frameCount;
			lastFrameTime = now;
		}
	}

	void Draw(Graphics& g, int x, int y, int w, int h, float angle = 0.0f) {
		if (!image) return;
		if (frameCount > 1) {
			GUID guid = FrameDimensionTime;
			image->SelectActiveFrame(&guid, frameIndex);
		}
		if (angle != 0.0f) {
			g.TranslateTransform((REAL)(x + w / 2), (REAL)(y + h / 2));
			g.RotateTransform(angle * 180.0f / (REAL)M_PI);
			g.TranslateTransform((REAL)-(x + w / 2), (REAL)-(y + h / 2));
		}
		g.DrawImage(image, x, y, w, h);
		if (angle != 0.0f) g.ResetTransform();
	}

	void Release() {
		if (image) { delete image; image = nullptr; }
		delays.clear();
	}
};

// === CD 기믹 ===
struct CDGimmick {
	float x, y;
	float dx, dy;  // 이동 방향
	float radius = 64.0f;
	int damage = 15;
};

// === 팬 기믹 ===
struct FanGimmick {
	float x, y;
	float windDx, windDy;  // 바람 방향
	float moveDx, moveDy;
	float width = 64.0f;   // 바람 폭
	float strength = 8.0f; // 밀림 강도
	float moveSpeed = 4.0f; // 바람 이동 속도 
	DWORD duration = 30000; // 30초간 지속
	DWORD spawnTime;
};

std::vector<CDGimmick> cdGimmicks;
std::vector<FanGimmick> fanGimmicks;

DWORD lastCDSpawnTime = 0;
DWORD lastFanSpawnTime = 0;
const DWORD CD_SPAWN_INTERVAL = 8000;  // 8초마다 CD 생성
const DWORD FAN_SPAWN_INTERVAL = 8000; // 12초마다 팬 생성

void SpawnCD() {
	CDGimmick cd;

	// 랜덤하게 맵 가장자리에서 시작
	int side = rand() % 4;
	float speed = 6.0f;

	switch (side) {
	case 0: // 위에서 아래로
		cd.x = rand() % MAP_WIDTH;
		cd.y = 0;
		cd.dx = 0;
		cd.dy = speed;
		break;
	case 1: // 아래에서 위로
		cd.x = rand() % MAP_WIDTH;
		cd.y = MAP_HEIGHT;
		cd.dx = 0;
		cd.dy = -speed;
		break;
	case 2: // 왼쪽에서 오른쪽으로
		cd.x = 0;
		cd.y = rand() % MAP_HEIGHT;
		cd.dx = speed;
		cd.dy = 0;
		break;
	case 3: // 오른쪽에서 왼쪽으로
		cd.x = MAP_WIDTH;
		cd.y = rand() % MAP_HEIGHT;
		cd.dx = -speed;
		cd.dy = 0;
		break;
	}

	cdGimmicks.push_back(cd);
}

void SpawnFan() {
	FanGimmick fan;
	fan.spawnTime = GetTickCount();

	// 랜덤하게 맵 한쪽 끝에서 다른 끝으로
	int direction = rand() % 4;

	switch (direction) {
	case 0: // 위에서 아래로
		fan.x = (float)(rand() % MAP_WIDTH);
		fan.y = 0.0f;
		fan.windDx = 0;
		fan.windDy = fan.strength;
		fan.moveDx = 0.0f;
		fan.moveDy = fan.moveSpeed;  // 아래로 이동
		break;
	case 1: // 아래에서 위로
		fan.x = (float)(rand() % MAP_WIDTH);     // 맵 전체 폭에서 랜덤
		fan.y = (float)MAP_HEIGHT;
		fan.windDx = 0;
		fan.windDy = -fan.strength;
		fan.moveDx = 0.0f;
		fan.moveDy = -fan.moveSpeed;  // 위로 이동
		break;
	case 2: // 왼쪽에서 오른쪽으로
		fan.x = 0.0f;
		fan.y = (float)(rand() % MAP_HEIGHT);    // 맵 전체 높이에서 랜덤
		fan.windDx = fan.strength;
		fan.windDy = 0.0f;
		fan.moveDx = fan.moveSpeed;  // 오른쪽으로 이동
		fan.moveDy = 0.0f;
		break;
	case 3: // 오른쪽에서 왼쪽으로
		fan.x = (float)MAP_WIDTH;
		fan.y = (float)(rand() % MAP_HEIGHT);    // 맵 전체 높이에서 랜덤
		fan.windDx = -fan.strength;
		fan.windDy = 0.0f;
		fan.moveDx = -fan.moveSpeed;  // 왼쪽으로 이동
		fan.moveDy = 0.0f;
		break;
	}

	fanGimmicks.push_back(fan);
}

// === 캐릭터 및 무기별 GIF 전역 인스턴스 ===
GifSprite playerGif, bossGif, boss2Gif, boss3Gif;
GifSprite enemyNormalGif, enemyFastGif, enemyTankGif;
GifSprite slashGif, circleGif, breathGif, slowGif;
GifSprite cdGif, fanGif;
ULONG_PTR gdiToken;

//전역
#define playerhp 200
int playerHP = playerhp;    // HP 초기값 200
bool gameOver = false;

bool keyLeft = false;
bool keyRight = false;
bool keyUp = false;
bool keyDown = false;

POINT mousePos = { 0, 0 };
POINT playerPos = { MAP_WIDTH / 2, MAP_HEIGHT / 2 }; // 맵 중앙

enum WeaponType {
	WEAPON_SLOW,
	WEAPON_CIRCLE,
	WEAPON_BREATH,
	WEAPON_SLASH,
	WEAPON_COUNT  // 무기 총 개수
};

struct Weapon {
	WeaponType type;
	DWORD lastAttackTime;
	DWORD cooldown;
	DWORD duration;
	bool active;
	int damage;
};

struct HomingWeapon {
	bool active = false;
	float x, y;
	int targetId = -1;  // 타겟 적의 id (vector 인덱스는 적이 지워지면 밀리므로 id로 추적)
	DWORD lastAttackTime = 0;
	DWORD duration = 3000; // 3초 동안 유지
	DWORD cooldown = 5000;
	float speed = 40.0f;
	int damage;
};

Weapon weapons[WEAPON_COUNT];

HomingWeapon homingWeapon;

//무기 관련 전역 변수
float weaponAngle = 0.0f; // 라디안
const int WEAPON_WIDTH = 128; // slash 무기 사이즈
const int WEAPON_HEIGHT = 32;
const float slashOffset = 64.0f;

const float CIRCLE_RADIUS = 75.0f;//원형 공격 사이즈
const float SLOW_RADIUS = 100.0f;//slow 사이즈
const float BREATH_RADIUS = 120.0f;//breath 사이즈

int cameraX = 0;
int cameraY = 0;

bool isChoosingWeapon = false;
int weaponChoices[3] = { -1, -1, -1 };  // 무기 인덱스
int selectedWeapon = -1;               // 선택된 무기 인덱스 (0,1,2)

const char* GetWeaponName(int type) {
	switch (type) {
	case WEAPON_SLOW: return "홈매트";
	case WEAPON_CIRCLE: return "전기장";
	case WEAPON_BREATH: return "에프킬라";
	case WEAPON_SLASH: return "파리채";
	case WEAPON_COUNT: return "소금총";
	default: return "Unknown";
	}
}
Gdiplus::Image* weaponImages[5] = { nullptr };

void LoadWeaponImages() {
	weaponImages[WEAPON_SLASH] = new Image(L"Resources/Weapon/slash.png");
	weaponImages[WEAPON_CIRCLE] = new Image(L"Resources/Weapon/circle.png");
	weaponImages[WEAPON_BREATH] = new Image(L"Resources/Weapon/breath.png");
	weaponImages[WEAPON_SLOW] = new Image(L"Resources/Weapon/slow.png");
	weaponImages[WEAPON_COUNT] = new Image(L"Resources/Weapon/homing.png");
}

// === 레벨업 카드 배치 (그리기와 클릭 판정이 같이 사용) ===
const int CARD_BOX_WIDTH = 200;
const int CARD_BOX_HEIGHT = 60;
const int CARD_GAP = 40;
const int CARD_IMG_SIZE = 100;

// i번째 카드의 텍스트 박스 좌상단
POINT GetWeaponCardOrigin(int i) {
	int totalWidth = 3 * CARD_BOX_WIDTH + 2 * CARD_GAP;
	int startX = (WINDOW_WIDTH - totalWidth) / 2;
	int y = WINDOW_HEIGHT * 3 / 5 - CARD_BOX_HEIGHT / 2;
	return { startX + i * (CARD_BOX_WIDTH + CARD_GAP), y };
}

// i번째 카드 전체 영역 (이미지 + 텍스트 박스)
RECT GetWeaponCardRect(int i) {
	POINT o = GetWeaponCardOrigin(i);
	int imgY = o.y - CARD_IMG_SIZE - 20;
	return { o.x - 5, imgY - 20, o.x + CARD_BOX_WIDTH + 5, o.y + CARD_BOX_HEIGHT + 5 };
}

void DrawWeaponSelectionUI(HDC hdc) {
	if (!isChoosingWeapon) return;

	const int boxWidth = CARD_BOX_WIDTH;
	const int boxHeight = CARD_BOX_HEIGHT;
	const int imgSize = CARD_IMG_SIZE;

	HFONT hFont = CreateFont(24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
		DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
		CLEARTYPE_QUALITY, VARIABLE_PITCH, TEXT("Segoe UI"));
	HFONT oldFont = (HFONT)SelectObject(hdc, hFont);

	for (int i = 0; i < 3; ++i) {
		POINT origin = GetWeaponCardOrigin(i);
		int x = origin.x;
		int y = origin.y;

		// 이미지 위치 계산
		int imgX = x + (boxWidth - imgSize) / 2;
		int imgY = y - imgSize - 20;

		// === 통합 외곽 박스 (이미지 + 텍스트 박스 포함) ===
		RECT outerBox = GetWeaponCardRect(i);
		HBRUSH outerBrush = CreateSolidBrush(RGB(60, 60, 60));
		FillRect(hdc, &outerBox, outerBrush);
		DeleteObject(outerBrush);

		// 외곽 테두리 강조 (선택 시 노란색)
		HPEN outerPen = CreatePen(PS_SOLID, 4, (i == selectedWeapon) ? RGB(255, 255, 0) : RGB(100, 100, 100));
		HPEN oldPen = (HPEN)SelectObject(hdc, outerPen);
		SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
		Rectangle(hdc, outerBox.left, outerBox.top, outerBox.right, outerBox.bottom);
		SelectObject(hdc, oldPen);
		DeleteObject(outerPen);

		// === 이미지 출력 ===
		Image* weaponImg = weaponImages[weaponChoices[i]];
		if (weaponImg) {
			Graphics graphics(hdc);
			graphics.DrawImage(weaponImg, imgX, imgY, imgSize, imgSize);
		}

		// === 텍스트 박스 (선택 박스) ===
		RECT boxRect = { x, y, x + boxWidth, y + boxHeight };
		HBRUSH boxBrush = CreateSolidBrush(RGB(80, 80, 80));
		FillRect(hdc, &boxRect, boxBrush);
		DeleteObject(boxBrush);

		// 텍스트 출력
		const char* name = GetWeaponName(weaponChoices[i]);
		SetBkMode(hdc, TRANSPARENT);
		SetTextColor(hdc, RGB(255, 255, 255));
		DrawTextA(hdc, name, -1, &boxRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	}

	SelectObject(hdc, oldFont);
	DeleteObject(hFont);
}

void ReleaseWeaponImages() {
	for (int i = 0; i < _countof(weaponImages); ++i) {  // 소금총(인덱스 WEAPON_COUNT)까지 해제
		delete weaponImages[i];
		weaponImages[i] = nullptr;
	}
}

void ShowWeaponSelection() {
	isChoosingWeapon = true;

	std::vector<int> indices = { 0, 1, 2, 3, 4 };

	// 난수 생성기 준비
	std::random_device rd;
	std::mt19937 g(rd());

	std::shuffle(indices.begin(), indices.end(), g);  // std::shuffle 사용!

	for (int i = 0; i < 3; ++i) {
		weaponChoices[i] = indices[i];
	}
}

constexpr int MIN_CLIENT_SIZE = 400;	// 창을 줄일 수 있는 최소 클라이언트 크기(정사각형 한 변)

struct ViewMap { int x, y, w, h; };

ViewMap GetViewMap(HWND hwnd) {
	RECT rc;
	GetClientRect(hwnd, &rc);
	if (rc.right <= 0 || rc.bottom <= 0) return { 0,0,WINDOW_WIDTH,WINDOW_HEIGHT };

	double sx = (double)rc.right / WINDOW_WIDTH;
	double sy = (double)rc.bottom / WINDOW_HEIGHT;
	double scale = (sx < sy) ? sx : sy;

	ViewMap v;
	v.w = (int)(WINDOW_WIDTH * scale);
	v.h = (int)(WINDOW_HEIGHT * scale);
	v.x = (rc.right - v.w) / 2;
	v.y = (rc.bottom - v.h) / 2;
	return v;
}

POINT ClientToLogical(HWND hwnd, int cx, int cy) {
	ViewMap v = GetViewMap(hwnd);
	POINT p;
	p.x = (cx - v.x) * WINDOW_WIDTH / v.w;
	p.y = (cy - v.y) * WINDOW_HEIGHT / v.h;
	return p;
}

LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);

void CheckLevelUp() {
	if (playerLevel >= 15) return;

	// 레벨업 필요 처치 수 = 현재 레벨 * 5
	int requiredKills = playerLevel * 5;

	if (killCount >= requiredKills) {
		playerLevel++;
		killCount = 0;
		playerHP = playerhp;
		ShowWeaponSelection();  // 무기 선택 시작
	}
}

enum BossType {
	BOSS_NONE,
	BOSS_BASIC,
	BOSS_DASH_SHOOT, // 추가: 돌진 + 탄막형 보스
	BOSS_DASH_AND_BULLET,
};

struct Boss {
	float x, y;
	int hp, maxHp;
	bool active;
	BossType type;

	Boss() : x(0), y(0), hp(0), maxHp(0), active(false), type(BOSS_NONE) {}

	void Init(BossType t, float px, float py) {
		type = t;
		active = true;
		x = px;
		y = py;

		switch (t) {
		case BOSS_BASIC:
			hp = maxHp = 1000;
			break;
		case BOSS_DASH_SHOOT:
			hp = maxHp = 800; // 예시: 덜 단단한 대신 공격적
			break;
		case BOSS_DASH_AND_BULLET:
			hp = maxHp = 1200;
			break;
		}
	}

	void DrawHealthBar(HDC hdc, int screenWidth) {
		if (!active) return;

		int barWidth = screenWidth - 40;
		int barHeight = 20;
		int x = 20;
		int y = 20;

		// 테두리
		Rectangle(hdc, x, y, x + barWidth, y + barHeight);

		// 체력 비율
		float ratio = (float)hp / maxHp;
		int filledWidth = (int)(barWidth * ratio);

		HBRUSH red = CreateSolidBrush(RGB(200, 0, 0));
		RECT healthRect = { x, y, x + filledWidth, y + barHeight };
		FillRect(hdc, &healthRect, red);
		DeleteObject(red);
	}
};

struct BossBullet {
	float x, y;      // 위치
	float dx, dy;    // 방향 (단위 벡터 * 속도)
	float speed;
	float radius = 8.0f; // 충돌 반경
};

bool showBossAlert = false;
DWORD bossAlertStartTime = 0;
const DWORD bossAlertDuration = 3000;  // 3초

void DrawBossAlert(HDC hdc) {
	DWORD now = GetTickCount();

	if (showBossAlert && now - bossAlertStartTime <= bossAlertDuration) {
		RECT alertRect = { 0, 200, 800, 400 };  // 사각형 위치
		HBRUSH redBrush = CreateSolidBrush(RGB(255, 0, 0));
		FillRect(hdc, &alertRect, redBrush);
		DeleteObject(redBrush);

		// 텍스트 추가 (선택사항)
		SetBkMode(hdc, TRANSPARENT);
		SetTextColor(hdc, RGB(255, 255, 255));
		DrawText(hdc, L"WARNING!", -1, &alertRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	}
	else {
		showBossAlert = false;  // 3초가 지나면 숨김
	}
}

Boss boss;
DWORD lastTargetShotTime = 0;
const DWORD shootInterval = 2000;
std::vector<BossBullet> bossBullets;
DWORD lastBossAttackTime = 0;
const DWORD bossAttackInterval = 3000; // 3초마다 공격

const DWORD dashInterval = 10000;

Boss boss2;
bool isDashing = false;
DWORD lastDashTime = 0;
float dashDx = 0, dashDy = 0;
DWORD dashStartTime = 0;
const DWORD dashDuration = 1000; // 돌진 유지 시간 (ms)
const float dashSpeed = 8.0f;

Boss boss3;
bool isDashing3 = false;
DWORD lastboss3AttackTime = 0;
DWORD lastboss3DashTime = 0;
DWORD lastboss3DashStartTime = 0;
float dash3Dx = 0, dash3Dy = 0;  // 보스2와 별도인 보스3 돌진 방향
const DWORD boss3AttackInterval = 2500;

DWORD bossAttackLastTime = 0;
DWORD bossLastAttackTick = 0;
int bossAttackStep = 0;
const DWORD bossAttackCooldown = 5000;  // 5초마다 공격 시작
const DWORD intervalBetweenAttacks = 300;  // 연속 공격 간격
const int bossBaseRange = 150;  // 첫 번째 공격 범위
const int bossRangeStep = 50;   // 공격할 때마다 증가할 범위
const int bossAttackCount = 3;  // 총 3회 연속 공격
const int bossAttackDamage = 20;

bool killedBoss = false;
bool killedBoss2 = false;
bool killedBoss3 = false;

// 무기 피격 판정을 보스 전체에 적용할 때 사용
Boss* const allBosses[] = { &boss, &boss2, &boss3 };

void SpawnBoss() {
	if (boss.active) return;

	float spawnX = playerPos.x + 200;
	float spawnY = playerPos.y - 100;
	boss.Init(BOSS_BASIC, spawnX, spawnY);
}
void Spawnboss2() {
	if (boss2.active) return;

	float spawnX = playerPos.x + 200;
	float spawnY = playerPos.y - 100;
	boss2.Init(BOSS_DASH_SHOOT, spawnX, spawnY);
}

void Spawnboss3() {
	if (boss3.active) return;

	float spawnX = playerPos.x + 200;
	float spawnY = playerPos.y - 100;
	boss3.Init(BOSS_DASH_AND_BULLET, spawnX, spawnY);
}

enum EnemyType {
	ENEMY_NORMAL,
	ENEMY_FAST,
	ENEMY_TANK
};

struct Enemy {
	int id = 0;  // 고유 id (소금총 타겟 추적용)
	float x, y;
	int hp;
	int type = ENEMY_NORMAL;
	int slowUntil = 0;

	float GetSpeed() const {
		float base = (type == ENEMY_FAST) ? 2.0f : 1.0f;
		if (GetTickCount() < slowUntil)
			return base * 0.5f;  // 슬로우 상태일 경우
		return base;
	}
};

std::vector<Enemy> enemies;
int nextEnemyId = 1;
DWORD lastSpawnTime = 0;

//화면 외곽에서 적 생성
void SpawnEnemy() {
	int edge = rand() % 4;
	Enemy e;
	e.id = nextEnemyId++;

	switch (edge) {
	case 0: // 위
		e.x = cameraX + rand() % WINDOW_WIDTH;
		e.y = cameraY - 32;
		break;
	case 1: // 아래
		e.x = cameraX + rand() % WINDOW_WIDTH;
		e.y = cameraY + WINDOW_HEIGHT + 32;
		break;
	case 2: // 왼쪽
		e.x = cameraX - 32;
		e.y = cameraY + rand() % WINDOW_HEIGHT;
		break;
	case 3: // 오른쪽
		e.x = cameraX + WINDOW_WIDTH + 32;
		e.y = cameraY + rand() % WINDOW_HEIGHT;
		break;
	}

	// 화면 기준 좌표 → 맵 좌표 변환
	// 30% 확률로 빠른 적 생성
	if (rand() % 100 < 20) {
		e.type = ENEMY_FAST;
		e.hp = 10;  // 예: 빠른 적은 체력 10
	}
	else if (rand() % 100 < 40) {
		e.type = ENEMY_TANK;
		e.hp = 20;  // 예: 빠른 적은 체력 10
	}
	else {
		e.type = ENEMY_NORMAL;
		e.hp = 10;  // 예: 일반 적은 체력 20
	}

	enemies.push_back(e);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) 
		return 1;

	WNDCLASS wc = { 0 };
	wc.lpfnWndProc = WndProc;
	wc.hInstance = hInstance;
	wc.lpszClassName = L"MyGameWindow";
	wc.hCursor = LoadCursor(NULL, IDC_ARROW);
	RegisterClass(&wc);

	RECT rect = { 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT };
	AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

	HWND hwnd = CreateWindow(L"MyGameWindow", L"BUG PATCHER",
		WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
		rect.right - rect.left, rect.bottom - rect.top,
		NULL, NULL, hInstance, NULL);

	ShowWindow(hwnd, nCmdShow);
	UpdateWindow(hwnd);

	MSG msg;
	while (GetMessage(&msg, nullptr, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	WSACleanup();
	return 0;
}

//맵 격자 나중에 지워도 됨
void DrawGrid(HDC hdc, int offsetX, int offsetY) {
	HPEN pen = CreatePen(PS_SOLID, 1, RGB(200, 200, 200));
	HPEN oldPen = (HPEN)SelectObject(hdc, pen);

	int startX = offsetX / TILE_SIZE;
	int startY = offsetY / TILE_SIZE;

	int endX = (offsetX + WINDOW_WIDTH) / TILE_SIZE + 1;
	int endY = (offsetY + WINDOW_HEIGHT) / TILE_SIZE + 1;

	for (int y = startY; y <= endY; ++y) {
		for (int x = startX; x <= endX; ++x) {
			int screenX = x * TILE_SIZE - offsetX;
			int screenY = y * TILE_SIZE - offsetY;
			Rectangle(hdc, screenX, screenY, screenX + TILE_SIZE, screenY + TILE_SIZE);
		}
	}

	SelectObject(hdc, oldPen);
	DeleteObject(pen);
}

void DrawExpBar(HDC hdc) {
	const int barX = 10;
	const int barY = 10;
	const int barWidth = 300;
	const int barHeight = 20;

	// 배경
	HBRUSH bgBrush = CreateSolidBrush(RGB(50, 50, 50));
	RECT bgRect = { barX, barY, barX + barWidth, barY + barHeight };
	FillRect(hdc, &bgRect, bgBrush);
	DeleteObject(bgBrush);

	// 현재 레벨에서 필요한 킬 수
	int requiredKills = playerLevel * 5;
	if (requiredKills == 0) requiredKills = 1;

	int progressWidth = barWidth * killCount / requiredKills;

	// 진행 바
	HBRUSH fillBrush = CreateSolidBrush(RGB(0, 200, 255)); // 밝은 파란색
	RECT fillRect = { barX, barY, barX + progressWidth, barY + barHeight };
	FillRect(hdc, &fillRect, fillBrush);
	DeleteObject(fillBrush);

	// 텍스트 표시
	TCHAR text[64];
	wsprintf(text, TEXT("Level %d (%d/%d)"), playerLevel, killCount, requiredKills);
	SetBkMode(hdc, TRANSPARENT);
	//SetTextColor(hdc, RGB(255, 255, 255));
	TextOut(hdc, barX + 5, barY + 2, text, lstrlen(text));
}

void DrawHealthBar(HDC hdc) {
	const int maxHP = 200;
	const int barWidth = 64;
	const int barHeight = 8;

	// 플레이어 화면 위치
	int screenPlayerX = playerPos.x - cameraX;
	int screenPlayerY = playerPos.y - cameraY;

	int barX = screenPlayerX - barWidth / 2;
	int barY = screenPlayerY + 32 + 4; // 플레이어 하단 + 여백

	// 배경 바
	HBRUSH bgBrush = CreateSolidBrush(RGB(50, 50, 50));
	RECT bgRect = { barX, barY, barX + barWidth, barY + barHeight };
	FillRect(hdc, &bgRect, bgBrush);
	DeleteObject(bgBrush);

	// 체력 진행 바
	int fillWidth = barWidth * playerHP / maxHP;
	HBRUSH hpBrush = CreateSolidBrush(RGB(255, 80, 80)); // 빨간색
	RECT fillRect = { barX, barY, barX + fillWidth, barY + barHeight };
	FillRect(hdc, &fillRect, hpBrush);
	DeleteObject(hpBrush);

	// 테두리
	HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
	HPEN oldPen = (HPEN)SelectObject(hdc, pen);
	SelectObject(hdc, GetStockObject(NULL_BRUSH));
	Rectangle(hdc, barX, barY, barX + barWidth, barY + barHeight);
	SelectObject(hdc, oldPen);
	DeleteObject(pen);
}

bool CheckCollision(const Enemy& e) {
	float dx = playerPos.x - e.x;
	float dy = playerPos.y - e.y;
	float distSq = dx * dx + dy * dy;
	float minDist = 32.0f; // 플레이어와 적이 32px 이하 거리면 충돌
	return distSq < (minDist * minDist);
}

void UpdateCamera() {
	cameraX = playerPos.x - WINDOW_WIDTH / 2;
	cameraY = playerPos.y - WINDOW_HEIGHT / 2;

	// 맵 경계 안으로 제한
	if (cameraX < 0) cameraX = 0;
	if (cameraY < 0) cameraY = 0;
	if (cameraX > MAP_WIDTH - WINDOW_WIDTH) cameraX = MAP_WIDTH - WINDOW_WIDTH;
	if (cameraY > MAP_HEIGHT - WINDOW_HEIGHT) cameraY = MAP_HEIGHT - WINDOW_HEIGHT;
}

bool PointInPolygon(const POINT* poly, int n, float x, float y) {
	int count = 0;
	for (int i = 0; i < n; ++i) {
		POINT p1 = poly[i];
		POINT p2 = poly[(i + 1) % n];

		if ((p1.y > y) != (p2.y > y)) {
			float atX = (float)(p2.x - p1.x) * (y - p1.y) / (p2.y - p1.y) + p1.x;
			if (x < atX)
				count++;
		}
	}
	return (count % 2) == 1;
}

bool RectPolygonCollision(const POINT* poly, int polyCount, float rectX, float rectY, float rectW, float rectH) {
	// 1. 적 사각형의 4점이 무기 폴리곤 안에 있는지
	POINT rectPts[4] = {
		{(int)rectX, (int)rectY},
		{(int)(rectX + rectW), (int)rectY},
		{(int)(rectX + rectW), (int)(rectY + rectH)},
		{(int)rectX, (int)(rectY + rectH)},
	};

	for (int i = 0; i < 4; i++) {
		if (PointInPolygon(poly, polyCount, (float)rectPts[i].x, (float)rectPts[i].y)) {
			return true;
		}
	}

	// 2. 무기 폴리곤의 점이 적 사각형 내부에 있는지
	for (int i = 0; i < polyCount; i++) {
		float px = (float)poly[i].x;
		float py = (float)poly[i].y;
		if (px >= rectX && px <= rectX + rectW &&
			py >= rectY && py <= rectY + rectH) {
			return true;
		}
	}

	return false;
}

void weaponCoolTime(Weapon& w) {
	//공격 판정
	DWORD now = GetTickCount();

	// 무기 상태 갱신 및 충돌 처리
	if (!w.active && now - w.lastAttackTime >= w.cooldown) {
		w.active = true;
		w.lastAttackTime = now;
	}

	if (w.active && now - w.lastAttackTime >= w.duration) {
		w.active = false;
	}
}

int FindBestTarget() {
	int bestIndex = -1;
	int maxHp = -1;
	float minDist = FLT_MAX;

	for (int i = 0; i < enemies.size(); ++i) {
		const Enemy& e = enemies[i];

		// 화면 내에 있는 적만 고려
		if (e.x < cameraX || e.x > cameraX + WINDOW_WIDTH ||
			e.y < cameraY || e.y > cameraY + WINDOW_HEIGHT) continue;

		if (e.hp > maxHp) {
			maxHp = e.hp;
			bestIndex = i;
			minDist = sqrtf((playerPos.x - e.x) * (playerPos.x - e.x) +
				(playerPos.y - e.y) * (playerPos.y - e.y));
		}
		else if (e.hp == maxHp) {
			float dist = sqrtf((playerPos.x - e.x) * (playerPos.x - e.x) +
				(playerPos.y - e.y) * (playerPos.y - e.y));
			if (dist < minDist) {
				bestIndex = i;
				minDist = dist;
			}
		}
	}
	return bestIndex;
}

// 마우스가 가리키는 방향(라디안). 서버의 파리채·에프킬라가 이 방향으로 나간다.
// 원작은 슬래시 타이머가 weaponAngle을 계산했지만 네트워크 모드에서는 그 타이머가 돌지 않아서 따로 계산한다
float CalcAimAngle() {
	int screenPlayerX = playerPos.x - cameraX;
	int screenPlayerY = playerPos.y - cameraY;
	return atan2f((float)(mousePos.y - screenPlayerY), (float)(mousePos.x - screenPlayerX));
}

void DrawWeaponEffects(Graphics& g, int sx, int sy, float angle, unsigned int activeBits) {
	if (activeBits & (1u << WEAPON_SLOW)) {		// 홈매트: 플레이어 중심 원
		slowGif.Draw(g, (int)(sx - SLOW_RADIUS), (int)(sy - SLOW_RADIUS),
			(int)(SLOW_RADIUS * 2), (int)(SLOW_RADIUS * 2));
	}
	if (activeBits & (1u << WEAPON_CIRCLE)) {	// 전기장: 플레이어 중심 원
		circleGif.Draw(g, (int)(sx - CIRCLE_RADIUS), (int)(sy - CIRCLE_RADIUS),
			(int)(CIRCLE_RADIUS * 2), (int)(CIRCLE_RADIUS * 2));
	}
	if (activeBits & (1u << WEAPON_BREATH)) {	// 에프킬라: 조준 방향 앞쪽
		breathGif.Draw(g,
			(int)(sx + cosf(angle) * slashOffset - BREATH_RADIUS / 2),
			(int)(sy + sinf(angle) * slashOffset - BREATH_RADIUS / 2),
			(int)BREATH_RADIUS, (int)BREATH_RADIUS, angle);
	}
	if (activeBits & (1u << WEAPON_SLASH)) {	// 파리채: 조준 방향 앞쪽
		slashGif.Draw(g,
			(int)(sx + cosf(angle) * slashOffset - WEAPON_WIDTH / 2),
			(int)(sy + sinf(angle) * slashOffset - WEAPON_HEIGHT / 2),
			WEAPON_WIDTH, WEAPON_HEIGHT, angle);
	}
}


// 서버가 보낸 누적 킬 수를 "지금 레벨에서 잡은 수"로 바꾼다 (경험치 바용)
int CalcLevelKills(int level, int totalKills) {
	int kills = totalKills - 5 * level * (level - 1) / 2;
	if (kills < 0) kills = 0;
	if (kills > level * 5) kills = level * 5;	// 카드 선택 대기 중이거나 만렙이면 바를 꽉 채운다
	return kills;
}

void SendNetInput(HWND hwnd) {
	if (g_autoMove) {
		static const uint8_t pat[4] = { 1 << 3,1 << 2,1 << 1,1 << 0 };
		g_udp.SendInput(pat[(GetTickCount() / 2000) % 4], CalcAimAngle());
		return;
	}
	uint8_t keys = 0;
	if (GetForegroundWindow() == hwnd) {	// 포커스가 없으면 키를 안 누른 것으로 보냄
		if (GetAsyncKeyState('W') & 0x8000) keys |= 1 << 0;	// KEY_W
		if (GetAsyncKeyState('A') & 0x8000) keys |= 1 << 1;	// KEY_A
		if (GetAsyncKeyState('S') & 0x8000) keys |= 1 << 2;	// KEY_S
		if (GetAsyncKeyState('D') & 0x8000) keys |= 1 << 3;	// KEY_D
	}
	g_udp.SendInput(keys, CalcAimAngle());	// 등록 전이면 UdpClient가 알아서 무시
}

void CALLBACK TimerProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime) {
	if (idEvent == TIMER_NET_INPUT) { SendNetInput(hwnd); return; }	// 무기 선택 중에도 입력은 계속 보냄
	if (idEvent == TIMER_NET_RENDER) { InvalidateRect(hwnd, NULL, FALSE); return; }
	if (isChoosingWeapon) return;
	if (gameOver || killedBoss3) return;  // 게임 오버/엔딩 후에는 무기 포함 모든 로직 정지

	switch (idEvent) {
	case 1: { // 게임 루프 (프레임마다 실행)
		if (showBossAlert||gameOver||killedBoss3) return;
		DWORD now = GetTickCount();  // 이번 틱 시각 (기믹 생성, 바람 지속시간, 보스3 패턴에서 공통 사용)
		const int speed = 4;

		if (keyLeft)  playerPos.x -= speed;
		if (keyRight) playerPos.x += speed;
		if (keyUp)    playerPos.y -= speed;
		if (keyDown)  playerPos.y += speed;

		// 맵 경계 체크
		if (playerPos.x < 0) playerPos.x = 0;
		if (playerPos.y < 0) playerPos.y = 0;
		if (playerPos.x > MAP_WIDTH) playerPos.x = MAP_WIDTH;
		if (playerPos.y > MAP_HEIGHT) playerPos.y = MAP_HEIGHT;

		UpdateCamera();

		if (currentState == GAME_PLAYING2) {
			// === CD 기믹 생성 ===
			if (now - lastCDSpawnTime >= CD_SPAWN_INTERVAL) {
				SpawnCD();
				lastCDSpawnTime = now;
			}

			// === 팬 기믹 생성 ===
			if (now - lastFanSpawnTime >= FAN_SPAWN_INTERVAL) {
				SpawnFan();
				lastFanSpawnTime = now;
			}
		}

		// === CD 이동 및 충돌 처리 ===
		for (auto it = cdGimmicks.begin(); it != cdGimmicks.end(); ) {
			it->x += it->dx;
			it->y += it->dy;

			// 플레이어와 충돌 체크
			float dx = it->x - playerPos.x;
			float dy = it->y - playerPos.y;
			float distSq = dx * dx + dy * dy;

			if (distSq <= (it->radius * it->radius)) {
				playerHP -= it->damage;
				it = cdGimmicks.erase(it);
				continue;
			}

			// 맵 밖으로 나가면 제거
			if (it->x < -50 || it->x > MAP_WIDTH + 50 ||
				it->y < -50 || it->y > MAP_HEIGHT + 50) {
				it = cdGimmicks.erase(it);
				continue;
			}

			++it;
		}

		// === 팬 기믹 처리 ===
		for (auto it = fanGimmicks.begin(); it != fanGimmicks.end(); ) {
			DWORD elapsed = now - it->spawnTime;

			if (elapsed >= it->duration) {
				it = fanGimmicks.erase(it);
				continue;
			}

			// === 바람 이동 처리 ===
			it->x += it->moveDx;
			it->y += it->moveDy;

			// 맵 밖으로 나가면 제거
			if (it->x < -200 || it->x > MAP_WIDTH + 200 ||
				it->y < -200 || it->y > MAP_HEIGHT + 200) {
				it = fanGimmicks.erase(it);
				continue;
			}

			// 플레이어 밀림 처리 (현재 바람 위치 기준으로 수정)
			bool playerInWind = false;
			if (it->windDx != 0) { // 수평 바람
				if (abs((int)playerPos.y - (int)it->y) <= (int)it->width &&
					abs((int)playerPos.x - (int)it->x) <= 100) {
					playerInWind = true;
				}
			}
			else { // 수직 바람
				if (abs((int)playerPos.x - (int)it->x) <= (int)it->width &&
					abs((int)playerPos.y - (int)it->y) <= 100) {
					playerInWind = true;
				}
			}

			if (playerInWind) {
				playerPos.x += it->windDx;
				playerPos.y += it->windDy;

				// 맵 경계 체크
				if (playerPos.x < 0) playerPos.x = 0;
				if (playerPos.y < 0) playerPos.y = 0;
				if (playerPos.x > MAP_WIDTH) playerPos.x = MAP_WIDTH;
				if (playerPos.y > MAP_HEIGHT) playerPos.y = MAP_HEIGHT;
			}

			// 적들 밀림 처리 (현재 바람 위치 기준으로 수정)
			for (auto& enemy : enemies) {
				bool enemyInWind = false;
				if (it->windDx != 0) { // 수평 바람
					if (abs((int)enemy.y - (int)it->y) <= (int)it->width &&
						abs((int)enemy.x - (int)it->x) <= 100) {
						enemyInWind = true;
					}
				}
				else { // 수직 바람
					if (abs((int)enemy.x - (int)it->x) <= (int)it->width &&
						abs((int)enemy.y - (int)it->y) <= 100) {
						enemyInWind = true;
					}
				}

				if (enemyInWind) {
					enemy.x += it->windDx;
					enemy.y += it->windDy;

					// 적 맵 경계 체크
					if (enemy.x < 0) enemy.x = 0;
					if (enemy.y < 0) enemy.y = 0;
					if (enemy.x > MAP_WIDTH) enemy.x = MAP_WIDTH;
					if (enemy.y > MAP_HEIGHT) enemy.y = MAP_HEIGHT;
				}
			}

			++it;
		}

		// 적 생성 (1초마다)
		if (playerLevel < 15) {
			if (GetTickCount() - lastSpawnTime > 1000) {
				// 경과 시간 (초)
				DWORD elapsed = (GetTickCount() - gameStartTime) / 1000;

				// 10초에 1마리씩 추가되게
				int spawnCount = 1 + elapsed / 10;
				spawnCount = min(spawnCount, 10); // 최대 10마리

				for (int i = 0; i < spawnCount; ++i) {
					SpawnEnemy();
				}

				lastSpawnTime = GetTickCount();
			}
		}

		// 적 이동
		for (auto& enemy : enemies) {
			float dx = playerPos.x - enemy.x;
			float dy = playerPos.y - enemy.y;
			float len = sqrt(dx * dx + dy * dy);

			if (len > 0.0f) {
				float speed = enemy.GetSpeed();  // 타입에 따라 속도 결정
				enemy.x += dx / len * speed;
				enemy.y += dy / len * speed;
			}
		}

		//나방
		//보스 스폰
		DWORD elapsed = GetTickCount() - gameStartTime;
		if (elapsed > 120000 && !boss.active && !killedBoss) {
			SpawnBoss();
			showBossAlert = true;
			bossAlertStartTime = GetTickCount();
		}
		if (elapsed > 180000 && !boss2.active && !killedBoss2) {
			Spawnboss2();
			showBossAlert = true;
			bossAlertStartTime = GetTickCount();
		}
		if (elapsed > 240000 && !boss3.active && !killedBoss3) {
			Spawnboss3();
			showBossAlert = true;
			bossAlertStartTime = GetTickCount();
		}

		//보스 이동
		if (boss.active) {
			float dx = playerPos.x - boss.x;
			float dy = playerPos.y - boss.y;
			float len = sqrtf(dx * dx + dy * dy);

			// 기본 이동
			if (len > 0.1f) {
				float bossSpeed = 1.5f;
				boss.x += dx / len * bossSpeed;
				boss.y += dy / len * bossSpeed;
			}

			if (boss.type == BOSS_BASIC) {
				// 기존 8방향 탄막
				if (GetTickCount() - lastBossAttackTime >= bossAttackInterval) {
					lastBossAttackTime = GetTickCount();
					const int numBullets = 8;
					for (int i = 0; i < numBullets; ++i) {
						float angle = i * (2 * M_PI / numBullets);
						BossBullet b = { boss.x, boss.y, cosf(angle) * 5.0f, sinf(angle) * 5.0f, 5.0f };
						bossBullets.push_back(b);
					}
				}
			}

		}
		if (boss2.active) {
			float dx = playerPos.x - boss2.x;
			float dy = playerPos.y - boss2.y;
			float len = sqrtf(dx * dx + dy * dy);

			// 기본 이동
			if (len > 0.1f) {
				float bossSpeed = 1.5f;
				boss2.x += dx / len * bossSpeed;
				boss2.y += dy / len * bossSpeed;
			}
			// 1) 주기적인 플레이어 방향 탄막
			if (GetTickCount() - lastTargetShotTime >= shootInterval) {
				lastTargetShotTime = GetTickCount();

				float tx = playerPos.x - boss2.x;
				float ty = playerPos.y - boss2.y;
				float len = sqrtf(tx * tx + ty * ty);
				if (len > 0.0f) {
					float vx = tx / len * 30.0f;
					float vy = ty / len * 30.0f;
					BossBullet b = { boss2.x, boss2.y, vx, vy, 6.0f };
					bossBullets.push_back(b);
				}
			}

			// 2) 주기적인 돌진
			if (!isDashing && GetTickCount() - lastDashTime >= dashInterval) {
				lastDashTime = GetTickCount();
				dashStartTime = GetTickCount();
				isDashing = true;

				float tx = playerPos.x - boss2.x;
				float ty = playerPos.y - boss2.y;
				float len = sqrtf(tx * tx + ty * ty);
				if (len > 0.0f) {
					dashDx = tx / len;
					dashDy = ty / len;
				}
			}
			if (isDashing) {
				boss2.x += dashDx * dashSpeed;
				boss2.y += dashDy * dashSpeed;

				if (GetTickCount() - dashStartTime >= dashDuration) {
					isDashing = false; // 돌진 종료
				}
			}
		}
		// 보스3 이동
		if (boss3.active) {
			float dx = playerPos.x - boss3.x;
			float dy = playerPos.y - boss3.y;
			float len = sqrtf(dx * dx + dy * dy);

			if (len > 0.1f) {
				float speed = 1.2f;
				boss3.x += dx / len * speed;
				boss3.y += dy / len * speed;
			}

			// 8방향 탄막
			if (now - lastboss3AttackTime >= boss3AttackInterval) {
				lastboss3AttackTime = now;
				for (int i = 0; i < 8; ++i) {
					float angle = i * (2 * M_PI / 8);
					BossBullet b;
					b.x = boss3.x;
					b.y = boss3.y;
					b.speed = 5.0f;
					b.dx = cosf(angle) * b.speed;
					b.dy = sinf(angle) * b.speed;
					bossBullets.push_back(b);
				}
			}

			// 2) 주기적인 돌진
			if (!isDashing3 && GetTickCount() - lastboss3DashTime >= dashInterval) {
				lastboss3DashTime = GetTickCount();
				lastboss3DashStartTime = GetTickCount();
				isDashing3 = true;

				float tx = playerPos.x - boss3.x;
				float ty = playerPos.y - boss3.y;
				float len = sqrtf(tx * tx + ty * ty);
				if (len > 0.0f) {
					dash3Dx = tx / len;
					dash3Dy = ty / len;
				}
			}
			if (isDashing3) {
				boss3.x += dash3Dx * dashSpeed;
				boss3.y += dash3Dy * dashSpeed;

				if (GetTickCount() - lastboss3DashStartTime >= dashDuration) {
					isDashing3 = false; // 돌진 종료
				}
			}

			//광역 공격
			// 1. 쿨타임 지난 경우 공격 시작
			if (now - bossAttackLastTime >= bossAttackCooldown && bossAttackStep == 0) {
				bossAttackStep = 1;
				bossLastAttackTick = now;
			}

			// 2. 공격 중이라면
			if (bossAttackStep > 0 && bossAttackStep <= bossAttackCount) {
				if (now - bossLastAttackTick >= intervalBetweenAttacks) {
					bossLastAttackTick = now;

					// 공격 범위 계산
					int currentRange = bossBaseRange + (bossAttackStep - 1) * bossRangeStep;

					float dx = playerPos.x - boss3.x;
					float dy = playerPos.y - boss3.y;
					float distance = sqrtf(dx * dx + dy * dy);

					if (distance <= currentRange) {
						playerHP -= bossAttackDamage;
						// 필요 시 피격 효과 추가
					}

					bossAttackStep++;

					// 공격 완료
					if (bossAttackStep > bossAttackCount) {
						bossAttackStep = 0;
						bossAttackLastTime = now;
					}
				}
			}

		}
		//보스 탄막 충돌체크
		for (auto it = bossBullets.begin(); it != bossBullets.end(); ) {
			it->x += it->dx;
			it->y += it->dy;

			// 플레이어와 충돌
			float dx = it->x - playerPos.x;
			float dy = it->y - playerPos.y;
			float distSq = dx * dx + dy * dy;
			float totalRadius = 16.0f + it->radius; // 플레이어 크기 고려

			if (distSq <= totalRadius * totalRadius) {
				playerHP -= 10; // 데미지
				it = bossBullets.erase(it);
				continue;
			}
			// 화면 밖 제거
			if (it->x < 0 || it->x > MAP_WIDTH || it->y < 0 || it->y > MAP_HEIGHT) {
				it = bossBullets.erase(it);
				continue;
			}

			++it;
		}
		
		if (boss.active && boss.hp <= 0) {
			boss.active = false;
			// 보스 처치 시 효과 (선택)
			killedBoss = true;	
			playerHP = playerhp;
		}
		if (boss2.active && boss2.hp <= 0) {
			boss2.active = false;
			// 보스 처치 시 효과 (선택)
			killedBoss2 = true;
			playerHP = playerhp;
		}
		if (boss3.active && boss3.hp <= 0) {
			boss3.active = false;
			// 보스 처치 시 효과 (선택)
			killedBoss3 = true;
			playerHP = playerhp;
		}
		CheckLevelUp();
		InvalidateRect(hwnd, NULL, FALSE);
		break;
	}
	case 2: { // 충돌 체크 (0.1초마다)
		if (debug) return;
		int collisionCount = 0;

		for (const auto& e : enemies) {
			if (CheckCollision(e)) {
				collisionCount++;
			}
		}

		if (collisionCount > 0) {
			playerHP -= collisionCount;
		}
		if (playerHP <= 0) {
			gameOver = true;
			InvalidateRect(hwnd, NULL, FALSE);  // 타이머가 모두 멈추므로 GAME OVER 화면을 여기서 갱신
		}
		if (boss.active) {
			float dx = boss.x - playerPos.x;
			float dy = boss.y - playerPos.y;
			float distSq = dx * dx + dy * dy;

			float bossRadius = 64.0f;
			float playerRadius = 16.0f; // 주인공 반지름 (대충 추정)
			float totalRadius = bossRadius + playerRadius;

			if (distSq <= totalRadius * totalRadius) {
				// 충돌 발생 시 데미지
				playerHP -= 5;
			}
		}
		if (boss2.active) {
			float dx = boss2.x - playerPos.x;
			float dy = boss2.y - playerPos.y;
			float distSq = dx * dx + dy * dy;

			float bossRadius = 64.0f;
			float playerRadius = 16.0f; // 주인공 반지름 (대충 추정)
			float totalRadius = bossRadius + playerRadius;

			if (distSq <= totalRadius * totalRadius) {
				// 충돌 발생 시 데미지
				playerHP -= 20;
			}
		}
		if (boss3.active) {
			float dx = boss3.x - playerPos.x;
			float dy = boss3.y - playerPos.y;
			float distSq = dx * dx + dy * dy;

			float bossRadius = 64.0f;
			float playerRadius = 16.0f; // 주인공 반지름 (대충 추정)
			float totalRadius = bossRadius + playerRadius;

			if (distSq <= totalRadius * totalRadius) {
				// 충돌 발생 시 데미지
				playerHP -= 10;
			}
		}
		break;
	}
	case 11: {//slash
		// 마우스 위치 기준 회전 각도 계산
		int screenPlayerX = playerPos.x - cameraX;
		int screenPlayerY = playerPos.y - cameraY;

		float dx = (float)(mousePos.x - screenPlayerX);
		float dy = (float)(mousePos.y - screenPlayerY);
		weaponAngle = atan2f(dy, dx); // 마우스 방향 각도 (라디안)

		// 무기 위치 및 폴리곤 계산
		float weaponCenterX = playerPos.x + cosf(weaponAngle) * slashOffset;
		float weaponCenterY = playerPos.y + sinf(weaponAngle) * slashOffset;

		POINT weaponPoly[4];
		for (int i = 0; i < 4; i++) {
			float x = (i < 2 ? -WEAPON_WIDTH / 2.0f : WEAPON_WIDTH / 2.0f);
			float y = (i % 3 == 0 ? -WEAPON_HEIGHT / 2.0f : WEAPON_HEIGHT / 2.0f);

			float rotatedX = x * cosf(weaponAngle) - y * sinf(weaponAngle);
			float rotatedY = x * sinf(weaponAngle) + y * cosf(weaponAngle);

			weaponPoly[i].x = (int)(weaponCenterX + rotatedX);
			weaponPoly[i].y = (int)(weaponCenterY + rotatedY);
		}

		weaponCoolTime(weapons[WEAPON_SLASH]);

		// 무기가 활성화된 경우 충돌 체크
		if (weapons[WEAPON_SLASH].active) {
			// 회전 사각형 충돌 처리
			// weaponPoly는 전역 혹은 적절한 위치에 정의되어 있어야 합니다.
			for (auto it = enemies.begin(); it != enemies.end(); ) {
				float ex = it->x - 16;
				float ey = it->y - 16;

				if (RectPolygonCollision(weaponPoly, 4, ex, ey, slashOffset, slashOffset)) {
					it->hp -= weapons[WEAPON_SLASH].damage;
					if (it->hp <= 0) {
						it = enemies.erase(it);
						killCount++;
						continue;
					}

				}
				++it;
			}
			// 보스 충돌 처리 추가
			if (boss.active && boss.hp > 0) {
				if (RectPolygonCollision(weaponPoly, 4, boss.x - 64, boss.y - 64, 128.0f, 128.0f)) {
					boss.hp -= weapons[WEAPON_SLASH].damage;
				}
			}
			if (boss2.active && boss2.hp > 0) {
				if (RectPolygonCollision(weaponPoly, 4, boss2.x - 64, boss2.y - 64, 128.0f, 128.0f)) {
					boss2.hp -= weapons[WEAPON_SLASH].damage;
				}
			}
			if (boss3.active && boss3.hp > 0) {
				if (RectPolygonCollision(weaponPoly, 4, boss3.x - 64, boss3.y - 64, 128.0f, 128.0f)) {
					boss3.hp -= weapons[WEAPON_SLASH].damage;
				}
			}
		}
		InvalidateRect(hwnd, NULL, FALSE);
		break;
	}
	case 12: {//circle
		// 원형 범위 충돌 처리
		for (auto it = enemies.begin(); it != enemies.end(); ) {
			float dx = it->x - playerPos.x;
			float dy = it->y - playerPos.y;
			float distSq = dx * dx + dy * dy;

			if (distSq <= CIRCLE_RADIUS * CIRCLE_RADIUS) {
				it->hp -= weapons[WEAPON_CIRCLE].damage;
				if (it->hp <= 0) {
					it = enemies.erase(it);
					killCount++;
					continue;
				}
			}
			++it;
		}
		for (Boss* b : allBosses) {
			if (!b->active || b->hp <= 0) continue;
			float dx = b->x - playerPos.x;
			float dy = b->y - playerPos.y;
			float distSq = dx * dx + dy * dy;

			if (distSq <= CIRCLE_RADIUS * CIRCLE_RADIUS) {
				b->hp -= weapons[WEAPON_CIRCLE].damage;  // 또는 데미지 수치 조정
			}
		}
		break;
	}
	case 13: { // BREATH 무기 자동 발동
		weaponCoolTime(weapons[WEAPON_BREATH]);

		if (!weapons[WEAPON_BREATH].active) break;

		// 공격 판정
		float cx = playerPos.x;
		float cy = playerPos.y;

		// 일반 적 대상
		for (auto it = enemies.begin(); it != enemies.end(); ) {
			float dx = it->x - cx;
			float dy = it->y - cy;
			float distSq = dx * dx + dy * dy;

			if (distSq <= BREATH_RADIUS * BREATH_RADIUS) {
				float angleToEnemy = atan2f(dy, dx);
				float angleDiff = fabsf(weaponAngle - angleToEnemy);

				if (angleDiff > M_PI) angleDiff = 2 * M_PI - angleDiff;

				if (angleDiff <= M_PI / 6) { // 60도 범위 내
					it->hp -= weapons[WEAPON_BREATH].damage;

					if (it->hp <= 0) {
						it = enemies.erase(it);
						killCount++;

						continue;
					}
				}
			}
			++it;
		}

		// 보스 대상
		for (Boss* b : allBosses) {
			if (!b->active || b->hp <= 0) continue;
			float dx = b->x - cx;
			float dy = b->y - cy;
			float distSq = dx * dx + dy * dy;

			float bossRadius = 64.0f;  // 128x128 보스 → 반지름 64
			float totalRadius = BREATH_RADIUS + bossRadius;

			if (distSq <= totalRadius * totalRadius) {
				float angleToBoss = atan2f(dy, dx);
				float angleDiff = fabsf(weaponAngle - angleToBoss);
				if (angleDiff > M_PI) angleDiff = 2 * M_PI - angleDiff;

				if (angleDiff <= M_PI / 6) {  // 60도 범위 내
					b->hp -= weapons[WEAPON_BREATH].damage;
				}
			}
		}

		InvalidateRect(hwnd, NULL, FALSE);
		break;
	}

	case 14: { // 슬로우 무기 (원형 범위, 적 속도 감소)
		//weaponCoolTime(weapons[WEAPON_SLOW]);  // 쿨타임 및 활성 상태 갱신

		if (weapons[WEAPON_SLOW].active) {
			for (auto& enemy : enemies) {
				float dx = enemy.x - playerPos.x;
				float dy = enemy.y - playerPos.y;
				float distSq = dx * dx + dy * dy;

				if (distSq <= SLOW_RADIUS * SLOW_RADIUS) {
					enemy.slowUntil = GetTickCount() + 32;  // 2틱간 속도 절반
				}
			}
		}

		break;
	}
	case 15: { // 추적 무기
		DWORD now = GetTickCount();

		if (!homingWeapon.active && now - homingWeapon.lastAttackTime >= homingWeapon.cooldown) {
			int idx = FindBestTarget();
			if (idx != -1) {
				homingWeapon.active = true;
				homingWeapon.lastAttackTime = now;
				homingWeapon.targetId = enemies[idx].id;
				homingWeapon.x = playerPos.x;
				homingWeapon.y = playerPos.y;
			}
		}

		if (homingWeapon.active) {
			auto targetIt = std::find_if(enemies.begin(), enemies.end(),
				[](const Enemy& e) { return e.id == homingWeapon.targetId; });

			// 시간 초과 또는 타겟이 다른 무기에 의해 이미 제거된 경우
			if (now - homingWeapon.lastAttackTime >= homingWeapon.duration || targetIt == enemies.end()) {
				homingWeapon.active = false;
				break;
			}

			Enemy& target = *targetIt;

			float dx = target.x - homingWeapon.x;
			float dy = target.y - homingWeapon.y;
			float len = sqrtf(dx * dx + dy * dy);

			if (len > 0.1f) {
				homingWeapon.x += dx / len * homingWeapon.speed;
				homingWeapon.y += dy / len * homingWeapon.speed;
			}

			// 충돌 판정 (중심 간 거리)
			float distSq = (target.x - homingWeapon.x) * (target.x - homingWeapon.x) +
				(target.y - homingWeapon.y) * (target.y - homingWeapon.y);
			if (distSq <= 20 * 20) {  // 대략적 충돌 반경
				target.hp -= homingWeapon.damage;
				if (target.hp <= 0) {
					enemies.erase(targetIt);
					killCount++;

				}
				homingWeapon.active = false;
			}
		}
		break;
	}

	}
}

void DrawBoss3AttackEffect(HDC hdc)
{
	if (bossAttackStep > 0 && bossAttackStep <= bossAttackCount)
	{
		int currentRange = bossBaseRange + (bossAttackStep - 1) * bossRangeStep;

		// 붉은색 점선 원 (공격 범위)
		HPEN hPen = CreatePen(PS_DASH, 2, RGB(255, 0, 0));
		HPEN oldPen = (HPEN)SelectObject(hdc, hPen);

		HBRUSH hBrush = (HBRUSH)GetStockObject(HOLLOW_BRUSH);
		HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, hBrush);

		Ellipse(hdc,
			boss3.x - currentRange - cameraX,
			boss3.y - currentRange - cameraY,
			boss3.x + currentRange - cameraX,
			boss3.y + currentRange - cameraY);

		SelectObject(hdc, oldPen);
		SelectObject(hdc, oldBrush);
		DeleteObject(hPen);
	}
}

// 무기 타이머 활성화 상태 플래그
bool isBreathEnabled = false;
bool isCircleEnabled = false;
bool isSlowEnabled = false;
bool isHomingEnabled = false;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	static HDC memDC;
	static HBITMAP memBM;
	static HBITMAP oldBM;

	switch (msg) {
	case WM_CREATE: {
		HDC hdc = GetDC(hwnd);
		memDC = CreateCompatibleDC(hdc);
		memBM = CreateCompatibleBitmap(hdc, WINDOW_WIDTH, WINDOW_HEIGHT);
		oldBM = (HBITMAP)SelectObject(memDC, memBM);
		ReleaseDC(hwnd, hdc);

		// === GDI+ 초기화 및 GIF 로드 ===
		GdiplusStartupInput gdiInput;
		GdiplusStartup(&gdiToken, &gdiInput, NULL);

		backgroundImg = new Bitmap(L"Resources/Map/MAP.png");
		menuBackgroundImg = new Bitmap(L"Resources/UI/mainmenu.png");
		playerGif.Load(L"Resources/Character/Player.gif");
		bossGif.Load(L"Resources/Character/Boss1.gif");
		boss2Gif.Load(L"Resources/Character/Boss2_flying.gif");
		boss3Gif.Load(L"Resources/Character/Boss3.gif");
		enemyNormalGif.Load(L"Resources/Character/enemyNormal.gif");
		enemyFastGif.Load(L"Resources/Character/enemyFast.gif");
		enemyTankGif.Load(L"Resources/Character/enemyTank.gif");
		slashGif.Load(L"Resources/Weapon/weapon_slash.gif");
		circleGif.Load(L"Resources/Weapon/weapon_circle.gif");
		breathGif.Load(L"Resources/Weapon/weapon_breath.gif");
		slowGif.Load(L"Resources/Weapon/weapon_slow.gif");
		cdGif.Load(L"Resources/Gimmick/CD.gif");
		fanGif.Load(L"Resources/Gimmick/wind.gif");
		LoadWeaponImages();
		mapPreviewImg1 = new Image(L"Resources/Map/map_grid_preview.png");
		mapPreviewImg2 = new Image(L"Resources/Map/map_gimmick_preview.png");
		endingImg = new Image(L"Resources/UI/patched.png");

		//타입, 막공시간, 쿨타임, 유지시간, 공격여부, 데미지
		weapons[WEAPON_SLASH] = { WEAPON_SLASH, 0, 1000, 200, false, 3 };
		weapons[WEAPON_CIRCLE] = { WEAPON_CIRCLE, 0, 0, 0, false, 1 };
		weapons[WEAPON_BREATH] = { WEAPON_BREATH, 0, 5000, 2500, false, 2 };
		weapons[WEAPON_SLOW] = { WEAPON_SLOW, 0, 0, 0, false, 0 };
		killCount = 0;
		return 0;
	}

	case WM_KEYDOWN:
		switch (wParam) {
		case 'A':  keyLeft = true; break;
		case 'D': keyRight = true; break;
		case 'W':    keyUp = true; break;
		case 'S':  keyDown = true; break;
		case VK_F2:
			if (!(lParam & 0x40000000))g_autoMove = !g_autoMove;// 키 반복 입력무시
			break;
		case '1':
			// 디버그 모드 토글 (키를 누르고 있을 때 반복 입력은 무시)
			if (currentState != GAME_START && !(lParam & 0x40000000)) debug = !debug;
			break;
		}
		if (currentState == GAME_START && wParam == VK_RETURN && !g_connected) {
			HINSTANCE hInst = (HINSTANCE)GetWindowLongPtr(hwnd, GWLP_HINSTANCE);
			DialogBox(hInst, MAKEINTRESOURCE(IDD_CONNECT), hwnd, ConnectDlgProc);	// 접속과 로그인은 대화상자가 한다
			InvalidateRect(hwnd, NULL, FALSE);
		}
		break;

	case WM_NET_LOGIN_OK:	// TCP 수신 스레드가 보냄
		g_myId = (int)wParam;
		if (g_udp.Start(g_serverIp, (uint8_t)wParam, (uint32_t)lParam, &g_snapshot))
			g_netStatus = L"로그인 성공, UDP 등록 중...";
		else
			g_netStatus = L"UDP 시작 실패";
		InvalidateRect(hwnd, NULL, FALSE);
		break;

	case WM_NET_UDP_OK:
		g_udp.OnUdpOk();
		g_netStatus = (g_myId == 0) ? L"맵을 선택하세요" : L"1P가 맵을 고르는 중...";
		currentState = GAME_MAP_SELECT;
		InvalidateRect(hwnd, NULL, TRUE);
		break;

	case WM_NET_GAME_START:
		currentState = (wParam == 0) ? GAME_PLAYING : GAME_PLAYING2;
		gameStartTime = GetTickCount();
		SetTimer(hwnd, TIMER_NET_INPUT, 33, (TIMERPROC)TimerProc);
		SetTimer(hwnd, TIMER_NET_RENDER, 16, (TIMERPROC)TimerProc);
		InvalidateRect(hwnd, NULL, TRUE);
		gameOver = false;		// 이전 판 결과 화면이 남지 않게
		killedBoss3 = false;
		break;


	case WM_NET_LEVEL_UP:	// 서버가 고른 무기 후보 3개로 카드 화면을 연다
		for (int i = 0; i < 3; ++i)
			weaponChoices[i] = (int)((wParam >> (8 * i)) & 0xFF);
		selectedWeapon = -1;
		isChoosingWeapon = true;
		InvalidateRect(hwnd, NULL, FALSE);
		break;


	case WM_NET_BOSS_ALERT:	// 서버가 보스 등장을 알림. 원작처럼 3초 동안 WARNING을 띄운다
		showBossAlert = true;
		bossAlertStartTime = GetTickCount();
		break;


	case WM_NET_GAME_RESULT:	
		if (wParam == 0) killedBoss3 = true;	// 엔딩 이미지(patched.png)를 띄우는 변수
		else gameOver = true;					// GAME OVER 박스를 띄우는 변수
		isChoosingWeapon = false;				// 카드 화면이 열려 있었으면 닫는다
		InvalidateRect(hwnd, NULL, FALSE);
		break;

	case WM_NET_DISCONNECTED:
		g_net.Close();
		g_udp.Stop();
		NetResetSnapshot();	// 다시 접속했을 때 새 서버의 tick이 이전 판보다 작아도 받도록
		g_connected = false;
		g_myId = -1;
		g_mapSent = false;
		g_selectedMap = -1;
		isChoosingWeapon = false;
		enemies.clear();
		boss.active = false;	
		boss2.active = false;
		boss3.active = false;
		bossBullets.clear();
		cdGimmicks.clear();
		fanGimmicks.clear();
		showBossAlert = false;
		gameOver = false;
		killedBoss3 = false;
		KillTimer(hwnd, TIMER_NET_INPUT);
		KillTimer(hwnd, TIMER_NET_RENDER);
		g_netStatus = L"서버와 연결이 끊겼습니다";
		currentState = GAME_START;
		InvalidateRect(hwnd, NULL, TRUE);
		break;

	case WM_KEYUP:
		switch (wParam) {
		case 'A':  keyLeft = false; break;
		case 'D': keyRight = false; break;
		case 'W':    keyUp = false; break;
		case 'S':  keyDown = false; break;
		}
		break;
	case WM_LBUTTONUP:
		if (currentState == GAME_LOADING) {
			POINT mp = ClientToLogical(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));	// 창 좌표 -> 800x800 기준 좌표
			int x = mp.x;
			int y = mp.y;

			// WM_LBUTTONUP or WM_LBUTTONDOWN에서 좌표 확인
			if (x >= 100 && x <= 700) {
				if (y >= 150 && y <= 300) { // 첫 번째 버튼
					currentState = GAME_PLAYING;
				}
				else if (y >= 340 && y <= 490) { // 두 번째 버튼
					currentState = GAME_PLAYING2;
				}
				InvalidateRect(hwnd, NULL, TRUE);
			}

		}
		break;
	case WM_LBUTTONDOWN:
		if (currentState == GAME_MAP_SELECT && g_myId == 0 && !g_mapSent) {	// 맵은 1P만 고른다
			POINT mp = ClientToLogical(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));	// 창 좌표 -> 800x800 기준 좌표
			int x = mp.x;
			int y = mp.y;

			if (x >= 100 && x <= 700) {
				int mapId = -1;
				if (y >= 150 && y <= 300) mapId = 0;		// 격자 맵
				else if (y >= 340 && y <= 490) mapId = 1;	// 기믹 맵
				if (mapId >= 0) {
					g_net.SendMapSelect((uint8_t)mapId);
					g_mapSent = true;
					g_selectedMap = mapId;
					g_netStatus = L"맵 선택 완료, 다른 플레이어를 기다리는 중...";
					InvalidateRect(hwnd, NULL, FALSE);
				}
			}
		}

		if (isChoosingWeapon) {
			POINT mp = ClientToLogical(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));	// 창 좌표 -> 800x800 기준 좌표
			int mx = mp.x;
			int my = mp.y;

			for (int i = 0; i < 3; ++i) {
				RECT r = GetWeaponCardRect(i);  // 화면에 그려진 카드 전체 영역

				if (mx >= r.left && mx <= r.right && my >= r.top && my <= r.bottom) {
					// 무기 강화는 서버가 한다. 클라는 몇 번째 카드를 골랐는지만 보낸다
					g_net.SendSelectWeapon((uint8_t)i);
					isChoosingWeapon = false;
					selectedWeapon = -1;
					InvalidateRect(hwnd, NULL, FALSE);
					break;
				}
			}
		}
		break;

	case WM_SIZE:	// 크기가 바뀌면 바로 다시 그린다
		InvalidateRect(hwnd, NULL, FALSE);
		return 0;

	case WM_SIZING: {	// 클라이언트 영역이 항상 정사각형(800:800)이 되도록 창 크기를 보정
		RECT* r = (RECT*)lParam;
		RECT frame = { 0, 0, 0, 0 };
		AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);	// 제목 줄·테두리 크기
		int fw = frame.right - frame.left;
		int fh = frame.bottom - frame.top;
		int cw = (r->right - r->left) - fw;		// 지금 클라이언트 영역
		int ch = (r->bottom - r->top) - fh;

		int side = (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT) ? cw
			: (wParam == WMSZ_TOP || wParam == WMSZ_BOTTOM) ? ch
			: (cw > ch ? cw : ch);		// 모서리를 끌 때는 더 큰 쪽에 맞춤
		if (side < MIN_CLIENT_SIZE) side = MIN_CLIENT_SIZE;

		// 끌고 있는 쪽 변을 움직여서 정사각형으로 맞춘다
		if (wParam == WMSZ_LEFT || wParam == WMSZ_TOPLEFT || wParam == WMSZ_BOTTOMLEFT)
			r->left = r->right - (side + fw);
		else
			r->right = r->left + (side + fw);
		if (wParam == WMSZ_TOP || wParam == WMSZ_TOPLEFT || wParam == WMSZ_TOPRIGHT)
			r->top = r->bottom - (side + fh);
		else
			r->bottom = r->top + (side + fh);
		return TRUE;
	}

	case WM_GETMINMAXINFO: {	// 너무 작게 줄이지 못하게
		RECT frame = { 0, 0, MIN_CLIENT_SIZE, MIN_CLIENT_SIZE };
		AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
		MINMAXINFO* mm = (MINMAXINFO*)lParam;
		mm->ptMinTrackSize.x = frame.right - frame.left;
		mm->ptMinTrackSize.y = frame.bottom - frame.top;
		return 0;
	}

	case WM_MOUSEMOVE:
		mousePos = ClientToLogical(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));	// 800x800 기준 좌표
		break;

	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC hdc = BeginPaint(hwnd, &ps);
		// 서버 스냅샷의 내 위치로 전역(playerPos, playerHP)을 덮어쓰고 카메라를 맞춘다
		NetPlayerView netPlayers[NET_MAX_PLAYERS];
		static std::vector<NetEnemyView> netEnemies;	// 매 프레임 새로 만들지 않고 재사용
		static std::vector<NetBossView> netBosses;
		static std::vector<NetBulletView> netBullets;
		static std::vector<NetGimmickView> netGimmicks;
		bool hasNet = (currentState == GAME_PLAYING || currentState == GAME_PLAYING2)
			&& g_myId >= 0 && NetGetState(netPlayers, netEnemies, netBosses, netBullets, netGimmicks);
		bool spectating = false;	// 내가 죽었고 상대는 살아 있으면 상대를 따라가며 본다
		if (hasNet) {

			cdGimmicks.clear();
			fanGimmicks.clear();
			for (const NetGimmickView& ng : netGimmicks) {
				if (ng.kind == 0) {	
					CDGimmick cd{};
					cd.x = (float)ng.x;
					cd.y = (float)ng.y;
					cd.dx = (float)ng.dirX;
					cd.dy = (float)ng.dirY;
					cdGimmicks.push_back(cd);
				}
				else {	
					FanGimmick fan{};
					fan.x = (float)ng.x;
					fan.y = (float)ng.y;
					fan.windDx = (float)ng.dirX;
					fan.windDy = (float)ng.dirY;
					fanGimmicks.push_back(fan);
				}
			}

			playerPos.x = netPlayers[g_myId].x;
			playerPos.y = netPlayers[g_myId].y;
			playerHP = (std::max)(netPlayers[g_myId].hp, 0);	// 음수면 체력 바가 거꾸로 그려지므로 0으로

			int other = 1 - g_myId;
			spectating = netPlayers[g_myId].hp <= 0 && netPlayers[other].hp > 0;
			if (spectating) {	// 카메라는 playerPos를 따라가므로 상대 위치로 바꾼다
				playerPos.x = netPlayers[other].x;
				playerPos.y = netPlayers[other].y;
			}

			UpdateCamera();
			// 레벨·경험치: 원작의 레벨 텍스트와 경험치 바(DrawExpBar)가 읽는 전역을 스냅샷 값으로 바꾼다
			playerLevel = netPlayers[g_myId].level;
			killCount = CalcLevelKills(netPlayers[g_myId].level, netPlayers[g_myId].killCount);

			// 적: 원작 그리기 코드가 읽는 전역 enemies를 스냅샷 값으로 바꾼다
			enemies.clear();
			for (const NetEnemyView& ne : netEnemies) {
				Enemy e{};
				e.id = ne.id;
				e.type = ne.type;
				e.x = (float)ne.x;
				e.y = (float)ne.y;
				enemies.push_back(e);
			}

			for (Boss* b : allBosses) b->active = false;
			bossAttackStep = 0;
			for (const NetBossView& nb : netBosses) {
				if (nb.type < BOSS_BASIC || nb.type > BOSS_DASH_AND_BULLET) continue;
				Boss& b = *allBosses[nb.type - 1];	// 보스1 -> boss, 보스2 -> boss2, 보스3 -> boss3
				b.active = true;
				b.type = (BossType)nb.type;
				b.x = (float)nb.x;
				b.y = (float)nb.y;
				b.hp = nb.hp;
				b.maxHp = nb.maxHp;
				if (nb.type == BOSS_DASH_AND_BULLET) bossAttackStep = nb.aoeStep;	// 보스3 광역 공격 원 (DrawBoss3AttackEffect가 읽음)
			}

			bossBullets.clear();
			for (const NetBulletView& nb : netBullets) {
				BossBullet bb{};
				bb.x = (float)nb.x;
				bb.y = (float)nb.y;
				bossBullets.push_back(bb);
			}
		}
		int offsetX = playerPos.x - WINDOW_WIDTH / 2;
		int offsetY = playerPos.y - WINDOW_HEIGHT / 2;
		switch (currentState) {
		case GAME_START:
			DrawStartScreen(memDC);
			break;
		case GAME_MAP_SELECT:
			DrawMapSelectScreen(memDC);
			break;
		case GAME_LOADING:
			SetTimer(hwnd, 1, 16, (TIMERPROC)TimerProc); // 이동 타이머
			SetTimer(hwnd, 2, 100, (TIMERPROC)TimerProc); // 충돌 타이머
			SetTimer(hwnd, 11, 16, (TIMERPROC)TimerProc); // slash 타이머
			SetTimer(hwnd, TIMER_NET_INPUT, 33, (TIMERPROC)TimerProc); // 네트워크 입력 송신 (TICK_MS)
			break;
		case GAME_PLAYING:
			// 배경 그리기
			FillRect(memDC, &ps.rcPaint, (HBRUSH)(COLOR_WINDOW + 1));

			// 격자 그리기
			DrawGrid(memDC, offsetX, offsetY);

			break;
		case GAME_PLAYING2:
			// === 배경 이미지 출력 ===
			Graphics graphics(memDC);

			// 배경 이미지의 (cameraX, cameraY)~(cameraX+WINDOW_WIDTH, cameraY+WINDOW_HEIGHT) 부분만 화면에 그림
			Rect srcRect(cameraX, cameraY, WINDOW_WIDTH, WINDOW_HEIGHT);
			Rect destRect(0, 0, WINDOW_WIDTH, WINDOW_HEIGHT);
			graphics.DrawImage(backgroundImg, destRect, srcRect.X, srcRect.Y, srcRect.Width, srcRect.Height, UnitPixel);
			break;
		}

		// 경계 처리
		if (offsetX < 0) offsetX = 0;
		if (offsetY < 0) offsetY = 0;
		if (offsetX > MAP_WIDTH - WINDOW_WIDTH) offsetX = MAP_WIDTH - WINDOW_WIDTH;
		if (offsetY > MAP_HEIGHT - WINDOW_HEIGHT) offsetY = MAP_HEIGHT - WINDOW_HEIGHT;

		// 화면 좌표에서 플레이어의 위치 계산
		int screenX = playerPos.x - offsetX;
		int screenY = playerPos.y - offsetY;

				// === 무기 그리기 (GIF) ===
		// 서버 스냅샷의 무기 비트와 조준 각도로 나와 상대의 무기 이펙트를 그린다
		if (hasNet) {
			// GIF 프레임은 한 화면에 한 번만 넘긴다
			slowGif.NextFrame();
			circleGif.NextFrame();
			breathGif.NextFrame();
			slashGif.NextFrame();

			Graphics graphics(memDC);
			for (int i = 0; i < NET_MAX_PLAYERS; ++i) {
				const NetPlayerView& p = netPlayers[i];
				if (p.hp <= 0) continue;	// 죽었거나 나간 플레이어는 이펙트도 그리지 않는다
				DrawWeaponEffects(graphics, p.x - cameraX, p.y - cameraY, p.aimAngle, p.weaponActiveBits);
			}
		}
		// 소금총 탄: 서버가 보낸 탄 위치에 나와 상대의 탄을 보라색 원으로 그린다
		if (hasNet) {
			HBRUSH hBrush = CreateSolidBrush(RGB(255, 0, 255));  // 보라색
			HBRUSH oldBrush = (HBRUSH)SelectObject(memDC, hBrush);
			for (int i = 0; i < NET_MAX_PLAYERS; ++i) {
				const NetPlayerView& p = netPlayers[i];
				if (!p.homingActive) continue;	// 죽음·접속 끊김·카드 선택 중이면 서버가 꺼서 보낸다
				int x = p.homingX - cameraX;
				int y = p.homingY - cameraY;
				Ellipse(memDC, x - 10, y - 10, x + 10, y + 10);
			}
			SelectObject(memDC, oldBrush);
			DeleteObject(hBrush);
		}


		// 적 그리기
		for (auto& enemy : enemies) {
			int ex = enemy.x - cameraX;
			int ey = enemy.y - cameraY;
			Graphics graphics(memDC);
			if (enemy.type == ENEMY_FAST) {
				enemyFastGif.NextFrame();
				enemyFastGif.Draw(graphics, ex - 16, ey - 16, 32, 32);
			}
			else if (enemy.type == ENEMY_TANK) {
				enemyTankGif.NextFrame();
				enemyTankGif.Draw(graphics, ex - 16, ey - 16, 32, 32);
			}
			else {
				enemyNormalGif.NextFrame();
				enemyNormalGif.Draw(graphics, ex - 16, ey - 16, 32, 32);
			}
		}

		for (const auto& b : bossBullets) {
			int sx = (int)(b.x - cameraX);
			int sy = (int)(b.y - cameraY);
			Ellipse(memDC, sx - 8, sy - 8, sx + 8, sy + 8);
		}

		DrawBoss3AttackEffect(memDC);

		// === 보스 그리기 (GIF) ===
		if (boss.active) {
			DrawBossAlert(memDC);  // memDC는 더블버퍼링
			int bx = boss.x - cameraX;
			int by = boss.y - cameraY;
			Graphics graphics(memDC);
			bossGif.NextFrame();
			bossGif.Draw(graphics, bx - 64, by - 64, 128, 128);
			boss.DrawHealthBar(memDC, WINDOW_WIDTH);
		}
		if (boss2.active) {
			DrawBossAlert(memDC);  // memDC는 더블버퍼링
			int bx = boss2.x - cameraX;
			int by = boss2.y - cameraY;
			Graphics graphics(memDC);
			boss2Gif.NextFrame();
			boss2Gif.Draw(graphics, bx - 64, by - 64, 128, 128);
			boss2.DrawHealthBar(memDC, WINDOW_WIDTH);
		}
		if (boss3.active) {
			DrawBossAlert(memDC);  // memDC는 더블버퍼링
			int bx = boss3.x - cameraX;
			int by = boss3.y - cameraY;
			Graphics graphics(memDC);
			boss3Gif.NextFrame();
			boss3Gif.Draw(graphics, bx - 64, by - 64, 128, 128);
			boss3.DrawHealthBar(memDC, WINDOW_WIDTH);
		}

		// 상대 플레이어 그리기
		if (hasNet && netPlayers[1 - g_myId].hp > 0) {
			int other = 1 - g_myId;
			int ox = netPlayers[other].x - cameraX;
			int oy = netPlayers[other].y - cameraY;
			Graphics graphics(memDC);
			playerGif.Draw(graphics, ox - 16, oy - 16, 32, 32);	

			SetBkMode(memDC, TRANSPARENT);
			SetTextColor(memDC, RGB(255, 255, 0));
			const wchar_t* label = (other == 0) ? L"1P" : L"2P";
			TextOutW(memDC, ox - 8, oy - 36, label, lstrlenW(label));

			// 상대 HP 바
			int bx = ox - 32, by = oy + 36;
			RECT bg = { bx, by, bx + 64, by + 8 };
			HBRUSH bgBrush = CreateSolidBrush(RGB(50, 50, 50));
			FillRect(memDC, &bg, bgBrush);
			DeleteObject(bgBrush);
			RECT fill = { bx, by, bx + 64 * netPlayers[other].hp / playerhp, by + 8 };
			HBRUSH hpBrush = CreateSolidBrush(RGB(255, 80, 80));
			FillRect(memDC, &fill, hpBrush);
			DeleteObject(hpBrush);
		}

		// 플레이어 그리기
		screenX = playerPos.x - cameraX;
		screenY = playerPos.y - cameraY;
		{
			if (!spectating && (currentState == GAME_PLAYING || currentState == GAME_PLAYING2)) {
				Graphics graphics(memDC);
				playerGif.NextFrame();
				playerGif.Draw(graphics, screenX - 16, screenY - 16, 32, 32);
			}
		}
		// === CD 기믹 그리기 (GIF) ===
		for (const auto& cd : cdGimmicks) {
			int cdX = (int)cd.x - cameraX;
			int cdY = (int)cd.y - cameraY;

			// 화면 내에 있을 때만 그리기
			if (cdX > -64 && cdX < WINDOW_WIDTH + 64 &&
				cdY > -64 && cdY < WINDOW_HEIGHT + 64) {

				Graphics graphics(memDC);
				cdGif.NextFrame();
				cdGif.Draw(graphics, cdX - (int)cd.radius, cdY - (int)cd.radius,
					(int)cd.radius * 2, (int)cd.radius * 2);
			}
		}

		// === 팬 기믹 그리기 (GIF) ===
		for (const auto& fan : fanGimmicks) {
			Graphics graphics(memDC);

			// 현재 바람 위치에 GIF 출력
			int drawX = (int)fan.x - cameraX;
			int drawY = (int)fan.y - cameraY;

			// 화면 내에 있을 때만 그리기
			if (drawX > -200 && drawX < WINDOW_WIDTH + 200 &&
				drawY > -200 && drawY < WINDOW_HEIGHT + 200) {

				fanGif.NextFrame();

				if (fan.windDx != 0) { // 수평 바람
					fanGif.Draw(graphics, drawX - 50, drawY - (int)fan.width,
						100, (int)fan.width * 2);
				}
				else { // 수직 바람
					fanGif.Draw(graphics, drawX - (int)fan.width, drawY - 50,
						(int)fan.width * 2, 100);
				}
			}
		}
		

		// 체력 표시
		if(currentState==GAME_PLAYING|| currentState == GAME_PLAYING2)
		{
			TCHAR text[128];
			DWORD elapsed = (GetTickCount() - gameStartTime) / 1000;

			SetTextColor(memDC, RGB(0, 0, 0));

			wsprintf(text, TEXT("레벨: %d"), playerLevel);
			TextOut(memDC, 10, 80, text, lstrlen(text));

			wsprintf(text, TEXT("플레이 시간: %d초"), elapsed);
			TextOut(memDC, 10, 110, text, lstrlen(text));

			DrawExpBar(memDC);

			if (spectating) {
				TextOut(memDC, 10, 140, L"관전 중", lstrlen(L"관전 중"));
			}
			else {
				DrawHealthBar(memDC);
			}
		}

		DrawWeaponSelectionUI(memDC);

		if (gameOver) {
			// === 배경 박스 ===
			const int boxWidth = 800;
			const int boxHeight = 300;
			int centerX = WINDOW_WIDTH / 2;
			int centerY = WINDOW_HEIGHT / 2;

			RECT gameOverBox = {
				centerX - boxWidth / 2,
				centerY - boxHeight / 2,
				centerX + boxWidth / 2,
				centerY + boxHeight / 2
			};

			// 검은 배경 박스
			HBRUSH blackBrush = CreateSolidBrush(RGB(0, 0, 0));
			FillRect(memDC, &gameOverBox, blackBrush);
			DeleteObject(blackBrush);

			// 텍스트 설정
			SetBkMode(memDC, TRANSPARENT);
			SetTextColor(memDC, RGB(255, 0, 0));

			HFONT hFont = CreateFont(40, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
				DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
				ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
			HFONT oldFont = (HFONT)SelectObject(memDC, hFont);

			// 텍스트 출력
			DrawText(memDC, L"GAME OVER", -1, &gameOverBox, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

			// 정리
			SelectObject(memDC, oldFont);
			DeleteObject(hFont);
		}

		if (killedBoss3 && endingImg) {
			Graphics g(memDC);
			g.DrawImage(endingImg, 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT);
		}

		// 최종 출력: 비율을 유지하며 확대·축소, 남는 곳은 검게
		ViewMap v = GetViewMap(hwnd);
		RECT rcClient;
		GetClientRect(hwnd, &rcClient);
		if (v.w < rcClient.right || v.h < rcClient.bottom) {	// 띠가 있을 때만
			HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
			RECT rcL = { 0, 0, v.x, rcClient.bottom };
			RECT rcR = { v.x + v.w, 0, rcClient.right, rcClient.bottom };
			RECT rcT = { v.x, 0, v.x + v.w, v.y };
			RECT rcB = { v.x, v.y + v.h, v.x + v.w, rcClient.bottom };
			FillRect(hdc, &rcL, black);
			FillRect(hdc, &rcR, black);
			FillRect(hdc, &rcT, black);
			FillRect(hdc, &rcB, black);
		}
		SetStretchBltMode(hdc, HALFTONE);	// 축소할 때 화질이 좋음
		SetBrushOrgEx(hdc, 0, 0, NULL);
		StretchBlt(hdc, v.x, v.y, v.w, v.h, memDC, 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT, SRCCOPY);

		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_DESTROY:
		g_net.Close();	// TCP 수신 스레드 종료
		g_udp.Stop();	// UDP 수신 스레드 종료
		// === GIF 메모리 해제 및 GDI+ 종료 ===
		if (backgroundImg) delete backgroundImg;
		if (menuBackgroundImg) delete menuBackgroundImg;
		playerGif.Release();
		bossGif.Release();
		boss2Gif.Release();
		boss3Gif.Release();
		enemyNormalGif.Release();
		enemyFastGif.Release();
		enemyTankGif.Release();
		cdGif.Release();
		fanGif.Release();
		slashGif.Release();
		circleGif.Release();
		breathGif.Release();
		slowGif.Release();
		ReleaseWeaponImages();
		delete mapPreviewImg1;
		delete mapPreviewImg2;
		delete endingImg;
		GdiplusShutdown(gdiToken);
		SelectObject(memDC, oldBM);
		DeleteObject(memBM);
		DeleteDC(memDC);
		PostQuitMessage(0);
		return 0;

	}

	return DefWindowProc(hwnd, msg, wParam, lParam);
}
