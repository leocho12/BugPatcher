#pragma once
#include <vector>

constexpr int NET_MAX_PLAYERS = 2;

struct NetPlayerView {
	int x, y;
	int hp;
	float aimAngle;
	unsigned int weaponActiveBits;	// 지금 이펙트를 보일 무기.
	int level;			// 현재 레벨
	int killCount;		// 누적 킬 수 (마지막으로 때린 적만 센다)
	bool homingActive;	// 소금총 탄이 날아가는 중인지
	int homingX, homingY; // 소금총 탄 위치
};

struct NetEnemyView {
	int id;
	int type;		// 0 일반, 1 빠름, 2 탱크 (GameTypes.h EnemyType과 같은 순서)
	int x, y;
};


struct NetBossView {
	int type;		// 1 보스1, 2 보스2, 3 보스3 (GameTypes.h BossType과 같은 순서)
	int x, y;
	int hp, maxHp;
	int aoeStep;	// 보스3 광역 공격 단계 (0이면 쉬는 중)
};

struct NetBulletView {
	int x, y;		// 보스 탄막 위치
};


struct NetGimmickView {
	int kind;		
	int x, y;
	int dirX, dirY;	
};

// 완성된 스냅샷이 있으면 true. 메인(UI) 스레드에서만 호출
bool NetGetState(NetPlayerView players[NET_MAX_PLAYERS], std::vector<NetEnemyView>& enemies,
	std::vector<NetBossView>& bosses, std::vector<NetBulletView>& bullets, std::vector<NetGimmickView>& gimmicks);

// 연결이 끊겼을 때 이전 판 스냅샷을 지운다. UDP 수신 스레드를 멈춘 뒤 메인(UI) 스레드에서 호출
void NetResetSnapshot();