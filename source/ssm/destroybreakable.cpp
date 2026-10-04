#include "../../include/core.h"
ConVar ebot_kill_breakables("ebot_kill_breakables", "0");

static bool IsBreakableRouteClear(Bot* bot, const Vector& destination, const bool destinationCrouched)
{
	// GoldSrc's crouching hull is centered 18 units below a standing origin.
	Vector start = bot->pev->origin;
	Vector end = destination;
	if (!(bot->pev->flags & FL_DUCKING))
		start.z -= 18.0f;
	if (!destinationCrouched)
		end.z -= 18.0f;

	TraceResult tr{};
	// Ignore players, but keep every solid obstacle (including other breakables).
	TraceHull(start, end, TraceIgnore::Monsters, head_hull, bot->m_myself, &tr);
	if (tr.fStartSolid || tr.fAllSolid || tr.flFraction < 1.0f)
		return false;

	// Only hold duck when the standing hull cannot use the same opening.
	start.z += 18.0f;
	end.z += 18.0f;
	TraceHull(start, end, TraceIgnore::Monsters, human_hull, bot->m_myself, &tr);
	if (tr.fStartSolid || tr.fAllSolid || tr.flFraction < 1.0f)
	{
		const float travelTime = (destination - bot->pev->origin).GetLength2D() /
			cmaxf(bot->pev->maxspeed / 3.0f, 1.0f);
		bot->m_duckTime = cmaxf(bot->m_duckTime, engine->GetTime() + cmaxf(1.0f, travelTime + 0.5f));
		bot->m_buttons |= IN_DUCK;
	}
	return true;
}

bool Bot::CanLeaveBreakable(void)
{
	// Visibility alone can see a head over a barricade. Require body clearance
	// even when both players share a waypoint (CheckReachable shortcuts that case).
	if (m_hasEnemiesNear && !FNullEnt(m_nearestEnemy) && IsAlive(m_nearestEnemy) &&
		(GetCachedPlayerTeam(m_nearestEnemy) != m_team || engine->GetFreeForAll()) &&
		(pev->origin - m_nearestEnemy->v.origin).GetLengthSquared() <= squaredf(384.0f) &&
		CheckVisibility(m_nearestEnemy))
	{
		if (IsBreakableRouteClear(this, m_nearestEnemy->v.origin,
			(m_nearestEnemy->v.flags & FL_DUCKING) != 0))
		{
			m_isEnemyReachable = true;
			return true;
		}

		// Keep opening the route toward a nearby enemy behind the barricade.
		m_isEnemyReachable = false;
		return false;
	}

	const int16_t waypointIndex = !m_navNode.IsEmpty() ? m_navNode.First() : m_currentWaypointIndex;
	if (!g_waypoint || !IsValidWaypoint(waypointIndex) || IsOnLadder())
		return false;

	const Path* const waypoint = g_waypoint->GetPath(waypointIndex);
	if (!waypoint || (waypoint->flags & WAYPOINT_LADDER))
		return false;

	return IsBreakableRouteClear(this, waypoint->origin, (waypoint->flags & WAYPOINT_CROUCH) != 0);
}

void Bot::DestroyBreakableStart(void)
{
	m_breakableAttackStep = 0;
	m_breakableAttackTime = 0.0f;
	SelectBestWeapon();
}

void Bot::DestroyBreakableUpdate(void)
{
	// DefaultUpdate normally refreshes enemies; it does not run during this task.
	if (m_isSlowThink)
		FindFriendsAndEnemiens();

	// Recheck before testing the target's health, including the tick it breaks.
	if (CanLeaveBreakable())
	{
		// An interrupted obstacle may still be needed later; do not ignore it.
		m_breakableEntity = nullptr;
		FinishCurrentProcess("breakable route cleared or nearby enemy reachable");
		DefaultUpdate();
		return;
	}

	if (!DestroyBreakableReq())
	{
		FinishCurrentProcess("sucsessfully destroyed a breakable");
		return;
	}

	if (ebot_kill_breakables.GetBool())
		m_breakableEntity->v.health = -1.0f;

	const float time = engine->GetTime();

	Vector lookTarget = m_breakableOrigin;
	if (m_breakableAttackStep >= 3)
	{
		Vector directionToGoal = m_destOrigin - pev->origin;
		if (directionToGoal.GetLengthSquared2D() > squaredf(1.0f))
		{
			directionToGoal = directionToGoal.Normalize2D();
			lookTarget = EyePosition() + directionToGoal * 256.0f;
			lookTarget.z = EyePosition().z;
		}
	}

	LookAt(lookTarget);
	if (pev->origin.z > m_breakableOrigin.z)
		m_duckTime = time + 1.0f;
	else if (!IsVisible(m_breakableOrigin, m_myself))
		m_duckTime = time + 1.0f;

	if (!m_isZombieBot && m_currentWeapon != Weapon::Knife)
		FireWeapon((pev->origin - m_breakableOrigin).GetLengthSquared());
	else
	{
		MoveTo(m_breakableOrigin, true);
		SelectBestWeapon();

		if (time >= m_breakableAttackTime)
		{
			m_buttons |= IN_ATTACK;
			m_breakableAttackStep = (m_breakableAttackStep + 1) % 6;
			m_breakableAttackTime = time + 0.22f;
		}
		else
			m_buttons &= ~IN_ATTACK;
	}

	IgnoreCollisionShortly();
	m_pauseTime = time + crandomfloat(2.0f, 7.0f);
}

void Bot::DestroyBreakableEnd(void)
{
	if (!FNullEnt(m_breakableEntity) && m_breakableEntity->v.health > 0.0f)
		m_ignoreEntity = m_breakableEntity;

	m_breakableEntity = nullptr;
	m_breakableAttackStep = 0;
	m_breakableAttackTime = 0.0f;
	m_breakableJumpTime = 0.0f;
}

bool Bot::DestroyBreakableReq(void)
{
	if (FNullEnt(m_breakableEntity))
		return false;

	if (m_breakableEntity->v.health <= 0.0f)
		return false;

	if (m_breakableEntity->v.takedamage == DAMAGE_NO)
		return false;

	if (m_ignoreEntity == m_breakableEntity)
		return false;

	return true;
}
