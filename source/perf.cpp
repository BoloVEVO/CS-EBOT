#include <chrono>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif
#include "../include/core.h"
#include "../include/perf.h"

ConVar ebot_profile("ebot_profile", "0");
ConVar ebot_profile_interval("ebot_profile_interval", "5");
ConVar ebot_profile_slow_ms("ebot_profile_slow_ms", "2");

namespace BotPerf {
thread_local int level = 0;
static thread_local Scope* current = nullptr;

struct Sample {
  unsigned int calls = 0;
  unsigned int slow = 0;
  double total = 0.0;
  double self = 0.0;
  double maximum = 0.0;
  float at = 0.0f;
  int bot = 0;
  int target = 0;
  int waypoint = -1;
  int goal = -1;
  bool zombie = false;
  bool slowThink = false;
  unsigned int cpuCalls = 0;
  double cpuTotal = 0.0;
  double cpuWall = 0.0;
  double maxCallCpu = -1.0;
};

static Sample samples[static_cast<int>(Metric::Count)];
struct MoveSample {
  Sample timing;
  unsigned int commandMsecTotal = 0;
  unsigned int commandMsecMax = 0;
  MoveCommand worstCommand{};
  bool hasDetails = false;
};
// Bits: zombie, valid selected enemy, attack button in the submitted command.
static MoveSample moveSamples[8];
static const char* names[] = {
#define EBOT_PERF_NAME(name) #name,
  EBOT_PERF_METRICS(EBOT_PERF_NAME)
#undef EBOT_PERF_NAME
};
static double windowStart = 0.0;
static double windowCpuStart = -1.0;
static double lastFrame = 0.0;
static double frameTotal = 0.0;
static double frameMax = 0.0;
static unsigned int frames = 0;
static double slowMs = 2.0;
static float lastGameTime = 0.0f;

static double Now() {
  // Game time is constant during a server frame; use monotonic wall time instead.
  return std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

static double ThreadNow() {
#ifdef _WIN32
  FILETIME creation, exitTime, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &creation, &exitTime, &kernel, &user))
    return -1.0;
  const double ticks = static_cast<double>(kernel.dwHighDateTime) * 4294967296.0 +
      kernel.dwLowDateTime + static_cast<double>(user.dwHighDateTime) * 4294967296.0 + user.dwLowDateTime;
  return ticks * 0.0001;
#else
  timespec time;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0)
    return -1.0;
  return static_cast<double>(time.tv_sec) * 1000.0 + time.tv_nsec * 0.000001;
#endif
}

static void Reset(double now) {
  for (auto& sample : samples)
    sample = Sample();
  for (auto& sample : moveSamples)
    sample = MoveSample();
  windowStart = lastFrame = now;
  windowCpuStart = ThreadNow();
  frameTotal = frameMax = 0.0;
  frames = 0;
}

void Scope::Start(const Bot* bot) {
  m_parent = current;
  m_bot = bot ? bot : (m_parent ? m_parent->m_bot : nullptr);
  m_children = 0.0;
  m_moveGroup = -1;
  m_moveMsec = 0;
  m_hasMoveDetails = false;
  current = this;
  m_start = Now();
  // Limit CPU-clock system calls to the two boundaries relevant to this capture.
  m_cpuStart = level >= 2 && (m_metric == Metric::BotThink || m_metric == Metric::RunPlayerMove)
      ? ThreadNow() : -1.0;
}

void Scope::SetMoveDetails(const float* angles, float forward, float side, float up,
                          unsigned int buttons, unsigned int impulse, unsigned int msec) {
  if (!m_active || level < 2 || m_moveGroup < 0 || !angles || !m_bot || !m_bot->pev)
    return;
  for (int i = 0; i < 3; ++i)
    m_moveCommand.angles[i] = angles[i];
  m_moveCommand.forward = forward;
  m_moveCommand.side = side;
  m_moveCommand.up = up;
  m_moveCommand.buttons = buttons;
  m_moveCommand.impulse = impulse;
  m_moveCommand.msec = msec;
  m_moveCommand.weapon = m_bot->m_currentWeapon;
  m_moveCommand.flags = m_bot->pev->flags;
  m_moveCommand.movetype = m_bot->pev->movetype;
  m_hasMoveDetails = true;
}

void Scope::CaptureMoveCommand(unsigned int buttons, unsigned int msec) {
  if (m_metric != Metric::RunPlayerMove || !m_bot)
    return;
  edict_t* enemy = m_bot->m_nearestEnemy;
  const bool hasTarget = !FNullEnt(enemy) && IsAlive(enemy) &&
      (GetCachedPlayerTeam(enemy) != m_bot->m_team || engine->GetFreeForAll());
  m_moveGroup = (m_bot->m_isZombieBot ? 4 : 0) | (hasTarget ? 2 : 0) |
      ((buttons & (IN_ATTACK | IN_ATTACK2)) ? 1 : 0);
  m_moveMsec = msec;
}

static void Record(Sample& sample, double elapsed, double children, const Bot* bot, double cpu) {
  ++sample.calls;
  sample.total += elapsed;
  sample.self += elapsed > children ? elapsed - children : 0.0;
  if (cpu >= 0.0) {
    ++sample.cpuCalls;
    sample.cpuTotal += cpu;
    sample.cpuWall += elapsed;
  }
  if (elapsed >= slowMs)
    ++sample.slow;
  if (sample.calls == 1 || elapsed > sample.maximum) {
    sample.maximum = elapsed;
    sample.maxCallCpu = cpu;
    sample.at = engine->GetTime();
    sample.bot = bot ? bot->m_index + 1 : 0;
    sample.target = bot && !FNullEnt(bot->m_nearestEnemy)
        ? ENTINDEX(bot->m_nearestEnemy) : 0;
    sample.waypoint = bot ? bot->m_currentWaypointIndex : -1;
    sample.goal = bot ? bot->m_currentGoalIndex : -1;
    sample.zombie = bot && bot->m_isZombieBot;
    sample.slowThink = bot && bot->m_isSlowThink;
  }
}

void Scope::Stop() {
  const double cpuEnd = m_cpuStart >= 0.0 ? ThreadNow() : -1.0;
  const double cpu = m_cpuStart >= 0.0 && cpuEnd >= m_cpuStart ? cpuEnd - m_cpuStart : -1.0;
  const double elapsed = Now() - m_start;
  Record(samples[static_cast<int>(m_metric)], elapsed, m_children, m_bot, cpu);
  if (m_moveGroup >= 0) {
    MoveSample& move = moveSamples[m_moveGroup];
    if (!move.timing.calls || elapsed > move.timing.maximum) {
      move.hasDetails = m_hasMoveDetails;
      if (m_hasMoveDetails)
        move.worstCommand = m_moveCommand;
    }
    Record(move.timing, elapsed, m_children, m_bot, cpu);
    move.commandMsecTotal += m_moveMsec;
    if (m_moveMsec > move.commandMsecMax)
      move.commandMsecMax = m_moveMsec;
  }
  current = m_parent;
  if (m_parent)
    m_parent->m_children += Now() - m_start;
}

static void Report(double now, int reportLevel) {
  const double cpuEnd = ThreadNow();
  const double windowCpu = windowCpuStart >= 0.0 && cpuEnd >= windowCpuStart ? cpuEnd - windowCpuStart : -1.0;
  int players = 0, bots = 0, zombies = 0, alive = 0;
  int aliveHumans = 0, aliveZombies = 0;
  for (int i = 0; i < cmin(engine->GetMaxClients(), 32); ++i) {
    edict_t* player = INDEXENT(i + 1);
    // Cached CFLAG_USED can include allocated but unoccupied client slots.
    if (!player || player->free || !IsValidPlayer(player) || !player->v.netname)
      continue;
    ++players;
    const Bot* bot = g_botManager->GetBot(i);
    if (IsAlive(player)) {
      ++alive;
      if (bot ? bot->m_isZombieBot : GetCachedPlayerTeam(player) == Team::Terrorist)
        ++aliveZombies;
      else
        ++aliveHumans;
    }
    if (bot) {
      ++bots;
      if (bot->m_isZombieBot)
        ++zombies;
    }
  }
  ServerPrint("[perf] t=%.3f map=%s window=%.0fms level=%d players=%d real=%d bots=%d zombie_bots=%d alive=%d alive_humans=%d alive_zombies=%d waypoints=%d matrix=%d frame_avg=%.3fms frame_max=%.3fms slow>=%.3fms thread_cpu=%.3fms",
      engine->GetTime(), GetMapName(), now - windowStart, reportLevel, players,
      players - bots, bots, zombies, alive, aliveHumans, aliveZombies,
      g_numWaypoints, g_isMatrixReady ? 1 : 0,
      frames ? frameTotal / frames : 0.0, frameMax, slowMs, windowCpu);
  for (int i = 0; i < static_cast<int>(Metric::Count); ++i) {
    const Sample& s = samples[i];
    if (!s.calls)
      continue;
    ServerPrint("[perf] %s calls=%u total=%.3fms self=%.3fms avg=%.3fms max=%.3fms slow=%u max_at=%.3f bot=#%d zombie=%d target=#%d wp=%d goal=%d slowthink=%d",
        names[i], s.calls, s.total, s.self, s.total / s.calls, s.maximum, s.slow,
        s.at, s.bot, s.zombie ? 1 : 0, s.target, s.waypoint, s.goal, s.slowThink ? 1 : 0);
    if (s.cpuCalls)
      ServerPrint("[perf-cpu] %s calls=%u wall=%.3fms cpu=%.3fms gap=%.3fms max_call_cpu=%.3fms",
          names[i], s.cpuCalls, s.cpuWall, s.cpuTotal,
          s.cpuWall > s.cpuTotal ? s.cpuWall - s.cpuTotal : 0.0, s.maxCallCpu);
  }
  for (int i = 0; i < 8; ++i) {
    const MoveSample& move = moveSamples[i];
    const Sample& s = move.timing;
    if (!s.calls)
      continue;
    ServerPrint("[perf-move] zombie=%d has_target=%d attack=%d calls=%u total=%.3fms self=%.3fms avg=%.3fms max=%.3fms slow=%u cmd_avg=%.3fms cmd_max=%ums max_at=%.3f bot=#%d target=#%d wp=%d goal=%d",
        (i & 4) ? 1 : 0, (i & 2) ? 1 : 0, (i & 1) ? 1 : 0,
        s.calls, s.total, s.self, s.total / s.calls, s.maximum, s.slow,
        static_cast<double>(move.commandMsecTotal) / s.calls, move.commandMsecMax,
        s.at, s.bot, s.target, s.waypoint, s.goal);
    if (move.hasDetails) {
      const MoveCommand& a = move.worstCommand;
      ServerPrint("[perf-args] zombie=%d has_target=%d attack=%d max_at=%.3f bot=#%d wall=%.3fms cpu=%.3fms msec=%u buttons=%u impulse=%u angles=(%.3f,%.3f,%.3f) move=(%.3f,%.3f,%.3f) weapon=%d flags=%d movetype=%d",
          (i & 4) ? 1 : 0, (i & 2) ? 1 : 0, (i & 1) ? 1 : 0,
          s.at, s.bot, s.maximum, s.maxCallCpu, a.msec, a.buttons, a.impulse,
          a.angles[0], a.angles[1], a.angles[2], a.forward, a.side, a.up,
          a.weapon, a.flags, a.movetype);
    }
  }
}

void BeginFrame() {
  const int requested = cclamp(ebot_profile.GetInt(), 0, 2);
  if (!requested) {
    level = 0;
    return;
  }
  const double now = Now();
  const float gameTime = engine->GetTime();
  const double threshold = cmaxf(ebot_profile_slow_ms.GetFloat(), 0.0f);
  if (requested != level || gameTime < lastGameTime || threshold != slowMs) {
    Reset(now);
  } else {
    const double gap = now - lastFrame;
    frameTotal += gap;
    if (gap > frameMax)
      frameMax = gap;
    ++frames;
  }
  level = requested;
  slowMs = threshold;
  lastGameTime = gameTime;
  lastFrame = now;
  const double interval = cclampf(ebot_profile_interval.GetFloat(), 1.0f, 60.0f) * 1000.0;
  if (now - windowStart >= interval) {
    // No active scopes here. Disable hooks during output and exclude report I/O
    // from the next frame-gap measurement as well as function timings.
    const int savedLevel = level;
    level = 0;
    Report(now, savedLevel);
    Reset(Now());
    level = savedLevel;
  }
}
}
