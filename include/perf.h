#pragma once

class Bot;

// Keep the names and fixed-size counters in sync without allocations or lookup maps.
#define EBOT_PERF_METRICS(X) \
  X(StartFrame) X(BotThink) X(BaseUpdate) X(UpdateClientInfoFast) X(UpdateClientInfoSlow) X(FrameThread) \
  X(DefaultUpdate) X(CheckSlowThink) X(FindFriendsAndEnemiens) X(FindEnemyEntities) \
  X(CheckVisibility) X(CheckReachable) X(FindGoalZombie) X(FindPath) \
  X(FindShortestPath) X(FindWaypoint) X(DoWaypointNav) X(MoveTo) X(CheckStuck) \
  X(MoveAction) X(HandleZombieBoost) X(KnifeAttack) X(RunPlayerMove) X(IsDeadlyDrop) \
  X(TraceLine) X(TraceHull) X(FindNearest) X(FindNearestToEnt) X(MustJump) \
  X(PathCost) X(SemiclipPMMove) X(SemiclipAddToFullPack) X(SemiclipTraceLine) \
  X(KnifeTraceBlocker) X(KnifeTraceTarget) X(TouchPost) X(CheckTouchEntity) X(SemiclipTouch)

namespace BotPerf {
enum class Metric {
#define EBOT_PERF_ENUM(name) name,
  EBOT_PERF_METRICS(EBOT_PERF_ENUM)
#undef EBOT_PERF_ENUM
  Count
};

// Only the engine thread is enabled by BeginFrame; worker threads remain disabled.
extern thread_local int level;
void BeginFrame();

struct MoveCommand {
  float angles[3];
  float forward, side, up;
  unsigned int buttons, impulse, msec;
  int weapon, flags, movetype;
};

class Scope {
public:
  explicit Scope(Metric metric, const Bot* bot = nullptr, int detail = 1)
      : m_metric(metric), m_active(level >= detail) {
    if (m_active)
      Start(bot);
  }
  ~Scope() {
    if (m_active)
      Stop();
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

  // Classify the actual movement command before engine callbacks can change it.
  void SetMoveCommand(unsigned int buttons, unsigned int msec) {
    if (m_active && level >= 2)
      CaptureMoveCommand(buttons, msec);
  }
  void SetMoveDetails(const float* angles, float forward, float side, float up,
                      unsigned int buttons, unsigned int impulse, unsigned int msec);

private:
  void CaptureMoveCommand(unsigned int buttons, unsigned int msec);
  void Start(const Bot* bot);
  void Stop();
  Metric m_metric;
  bool m_active;
  const Bot* m_bot;
  Scope* m_parent;
  double m_start;
  double m_children;
  int m_moveGroup;
  unsigned int m_moveMsec;
  MoveCommand m_moveCommand;
  bool m_hasMoveDetails;
  double m_cpuStart;
};
}
