#pragma once
#include <WinSock2.h>
#include <Windows.h>
#include <atomic>
#include <random>
#include <vector>
#include "EventQueue.h"
#include "Events.h"
#include "WeaponDef.h"
#include "BossDef.h"
#include "GimmickDef.h"
struct C2S_Input;
struct C2S_SelectWeapon;

// 플레이어가 가진 무기 1개의 상태
struct WeaponState {
	uint8_t level = 0;// 0이면 아직 없는 무기
	bool active = false;// 지금 판정이 켜져 있는지 (화면에 이펙트를 보이는지)
	int64_t lastFireMs = 0;// 마지막으로 발동한 게임 시간 (쿨타임 기준)
	int64_t lastTickMs = 0;// 마지막으로 판정한 게임 시간 (tickMs 간격 기준)
};

// 소금총 탄 1발 (플레이어마다 최대 1발)
struct HomingState {
	bool active = false;
	float x = 0, y = 0;
	uint16_t targetId = 0;// 쫓는 적의 id (적이 지워져도 밀리지 않게 번호 대신 id로 찾는다)
	int8_t bossIdx = -1;// 0~2면 bosses[bossIdx]를 쫓는 중, -1이면 targetId의 일반 적을 쫓는 중
};

// 서버가 들고있는 플레이어 1명의 상태
struct ServerPlayer {
	bool active = false;// 현재 접속 상태인지
	float x = 0, y = 0;// 현재 위치(위치는 float로 계산하고 패킷 크기를 줄이기 위해 스냅샷을 보낼때는 int16으로 변환)
	int hp = PLAYER_MAX_HP;
	uint8_t lastkeys = 0;// 마지막으로 받은 키 입력
	float aimAngle = 0;
	uint32_t lastseq = 0;// 마지막으로 받은 입력 패킷의 시퀀스 번호(늦게 도착한건 버림)
	uint64_t lastInputMs = 0;// 마지막으로 입력을 받은 게임 시간 (입력이 끊겼는지 판단)
	WeaponState weapons[WEAPON_COUNT];// 무기별 상태 (WeaponType 순서)
	HomingState homing;// 소금총 탄
	int killCount = 0;// 이 플레이어가 마지막으로 때려서 잡은 적 수
	int level = 1;
	int levelKills = 0;// 현재 레벨에서 잡은 킬
	int pendingLevelUps = 0;// 카드 선택 중 올라간 레벨업 대기 수
	bool choosing = false;// 카드 선택 중
	uint8_t choices[LEVELUP_CHOICES] = {};
};

// 서버가 들고있는 적 1마리의 상태
struct ServerEnemy {
	uint16_t id = 0;// 고유 번호. EnemyState.id와 같은 크기
	uint8_t type = ENEMY_NORMAL;// EnemyType
	float x = 0, y = 0;
	int hp = 0;
	uint64_t slowUntil = 0;// 게임 시간(nowMs)이 이 값보다 작으면 슬로우 상태
	int8_t lastHitBy = -1;// 마지막으로 때린 플레이어 번호. 죽으면 그 플레이어가 킬을 얻는다
};

struct ServerBoss {
	bool active = false, killed = false;
	uint8_t type = 0;
	float x = 0, y = 0;
	int hp = 0;
	int maxHp = 0;
	int64_t lastAttackMs = 0;// 마지막으로 공격한 게임 시간
	int64_t lastDashMs = 0;// 마지막으로 돌진한 게임 시간
	int64_t dashStartMs = 0;// 돌진 시작 게임 시간
	bool dashing = false;// 돌진 중인지
	float dashDx = 0, dashDy = 0;
	uint8_t aoeStep = 0;// 현재 AOE 단계
	int64_t aoeLastMs = 0;// 마지막으로 AOE 판정한 게임 시간
	int64_t aoeTickMs = 0;// 마지막으로 AOE 단계가 바뀐 게임 시간
};
struct ServerBullet { float x, y, vx, vy; };
struct ServerGimmick { uint8_t kind = GIMMICK_CD; float x = 0, y = 0; int8_t dirX = 0, dirY = 0; uint64_t spawnMs = 0; };
class World {
public:
	void Init(EventQueue<RecvEvent>* recvQ, EventQueue<SendEvent>* sendQ,
		HANDLE startEvent, const GameStartInfo* startInfo);
	static DWORD WINAPI ThreadMain(LPVOID self);
	void OnInput(int playerId, const C2S_Input& pkt);
	void OnSelectWeapon(int playerId, const C2S_SelectWeapon& pkt);
	void OnDisconnect(int playerId);
	void SpawnPlayer();// 게임 시작 시 위치, HP 초기화
	void UpdatePlayers();// 한 틱만큼 이동
	void SpawnEnemiesPerTick();// 이번 틱에 만들 적 수를 정해 생성 (1초마다 1~10마리, 나머지 틱은 0마리)
	void UpdateEnemies();// 적을 한 틱만큼 이동
	void UpdateContactDamage();// 100ms마다 적과 닿은 플레이어 HP 감소
	void UpdateWeapons();// 플레이어별 무기 5종 판정과 킬 처리
	void GrantWeapon(int playerId, int weaponType);// 무기를 처음 얻거나 강화한다 (레벨업 카드 선택 효과)
	void Update(uint32_t dtMs);// 한 틱 시뮬레이션
	void SendSnapshot();// 현재 상태를 S2C_SNAPSHOT으로 만들어 송신 큐에 넣음
	void BroadcastGameStart();// 시작 위치를 정한 뒤 S2C_GAME_START를 두 클라에 보냄
	void BroadcastBossAlert(uint8_t bossType);// 보스 등장을 두 클라에 알림
	void BroadcastGameResult(uint8_t result);// 게임 결과(클리어 / 게임 오버)를 두 클라에 알림
	void Stop(){ running = false; }// 서버 종료시 메인이 호출

	bool weaponsEnabled = true;
	bool bossesEnabled = true;
	bool gimmicksEnabled = true;
private:
	EventQueue<RecvEvent>* recvQ = nullptr;		
	EventQueue<SendEvent>* sendQ = nullptr;		
	HANDLE startEvent = nullptr;				
	const GameStartInfo* startInfo = nullptr;
	ServerPlayer players[MAX_PLAYERS];
	void Run();
	void ProcessRecvEvents();
	void SpawnEnemy();// 적 1마리 생성
	const ServerPlayer* PickTarget(const ServerEnemy& e) const;// 적이 쫓아갈 플레이어
	const ServerPlayer* PickTargetAt(float x, float y) const;// 이 좌표에서 가장 가까운 살아있는 플레이어

	void ResetWeapons(ServerPlayer& p);// 게임 시작 시 무기 초기화 (파리채 1레벨만 가지고 시작)
	void DamageEnemy(ServerEnemy& e, int damage, int playerId);// 피해를 주고 마지막으로 때린 플레이어를 기록
	void ReapDeadEnemies();// HP가 0 이하인 적을 지우고 킬을 마지막으로 때린 플레이어에게 준다
	void OnKill(int playerId);
	void TryStartLevelUp(int playerId);
	void SendLevelUp(int playerId);// 레벨업한 플레이어에게 카드 3장을 보냄
	void UpdateSlash(int playerId);// 파리채
	void UpdateCircle(int playerId);// 전기장
	void UpdateBreath(int playerId);// 에프킬라
	void UpdateSlow(int playerId);// 홈매트
	void UpdateHoming(int playerId);// 소금총
	int FindHomingTarget(const ServerPlayer& p) const;// 소금총이 노릴 적: 화면 안에서 HP가 가장 높은 적(같으면 가까운 적)의 번호, 없으면 -1
	int FindHomingBoss(const ServerPlayer& p) const;// 소금총이 노릴 보스: 화면 안에서 HP가 가장 높은 보스의 번호, 없으면 -1
	void SpawnBosses();// 정해진 시각이 되면 보스 등장 + 알림
	void UpdateBosses();// 보스 이동, 탄막, 돌진, 광역 공격
	void UpdateBossBullets();// 보스 탄 이동과 플레이어 충돌
	void DamageBoss(ServerBoss& b, int damage);
	void ReapDeadBosses();// HP 0 이하 보스 처리 + 생존 플레이어 HP 회복
	void AddBullet(float x, float y, float vx, float vy);
	void FireRing(const ServerBoss& b, float speed);// 8방향 탄막
	void CheckGimmick();// 기믹 생성 판단
	void SpawnGimmick(uint8_t kind);// 기믹 생성
	void UpdateGimmicks();// 기믹 이동, 플레이어 충돌
	void CheckGameResult();// 보스3 처치면 클리어, 살아 있는 플레이어가 없으면 게임 오버

	std::vector<ServerEnemy> enemies;
	uint16_t nextEnemyId = 1;
	ServerBoss bosses[3];
	std::vector<ServerBullet> bullets;
	std::vector<ServerGimmick>gimmicks;
	uint64_t lastCDSpawnMs = 0;// 마지막으로 CD를 만든 게임 시간
	uint64_t lastFanSpawnMs = 0;// 마지막으로 FAN을 만든 게임 시간
	bool finished = false;// 결과가 나면 true. 이후에는 시뮬레이션을 멈춘다
	uint64_t lastSpawnMs = 0;// 마지막으로 적을 만든 게임 시간
	uint64_t lastContactMs = 0;// 마지막 접촉 판정 게임 시간
	std::mt19937 rng{ std::random_device{}() };// 월드 스레드만 사용
	uint64_t nowMs = 0;// 게임 시간. 틱마다 TICK_MS씩 누적
	uint32_t tick = 0;// 스냅샷 번호
	std::atomic<bool> running{ true };
	std::vector<RecvEvent> recvBuf;
};
