#include "Role.hpp"
#include "Logger.hpp"
#include "utils.hpp"

#include <limits>


// Thread model (audit-threading #2): RoleManager's cache is only
// mutated/read on the main SA-MP thread. Callers on the WebSocket/HTTP
// threads must Dispatch() the AddRole/RemoveRole/Update call (Guild.cpp
// does this for every gateway/REST path that creates or changes roles).

Role::Role(RoleId_t pawn_id, json const &data) :
	m_PawnId(pawn_id)
{
	if (!utils::TryGetJsonString(data, "id", m_Id)
		|| !utils::IsValidSnowflake(m_Id))
	{
		m_Id.clear();
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"invalid JSON: expected snowflake \"id\" in \"{}\"",
			utils::DumpJsonForLog(data));
		return;
	}

	Update(data);
}

void Role::Update(json const &data)
{
	// Parse into temporaries first: a partially invalid payload must
	// not leave half-updated fields behind, and permissions is parsed
	// with the non-throwing ParseSnowflake instead of std::stoull on a
	// possibly empty string (audit-threading #7/#8).
	std::string name = m_Name;
	std::uint64_t color = m_Color;
	bool hoist = m_Hoist;
	std::uint64_t position = m_Position;
	std::string permissions;
	std::uint64_t permissions_value = m_Permissions;
	bool mentionable = m_Mentionable;

	// Every field is attempted (no short-circuit) and each accessor
	// falls back to the current value, so a missing/wrong-typed field
	// keeps the old value instead of resetting it.
	bool valid = true;
	valid = utils::TryGetJsonString(data, "name", name, name) && valid;
	valid = utils::TryGetJsonUInt(data, "color", color, color)
		&& color <= std::numeric_limits<unsigned int>::max() && valid;
	valid = utils::TryGetJsonBool(data, "hoist", hoist, hoist) && valid;
	valid = utils::TryGetJsonUInt(data, "position", position, position)
		&& position <= std::numeric_limits<unsigned int>::max() && valid;
	valid = utils::TryGetJsonString(data, "permissions", permissions)
		&& utils::ParseSnowflake(permissions, permissions_value) && valid;
	valid = utils::TryGetJsonBool(data, "mentionable", mentionable,
		mentionable) && valid;

	m_Name = name;
	m_Color = static_cast<unsigned int>(color);
	m_Hoist = hoist;
	m_Position = static_cast<unsigned int>(position);
	m_Permissions = permissions_value;
	m_Mentionable = mentionable;
	_valid = valid && !m_Id.empty();

	// Optional fields (phase 2): a missing/null/wrong-typed value
	// keeps the previous one instead of invalidating the role --
	// partial payloads must not wipe what a full payload stored.
	// An explicit JSON null clears icon/unicode_emoji.
	if (json const *icon = utils::FindJsonValue(data, "icon"))
	{
		if (icon->is_string())
			m_Icon = icon->get<std::string>();
		else if (icon->is_null())
			m_Icon.clear();
	}
	if (json const *emoji = utils::FindJsonValue(data, "unicode_emoji"))
	{
		if (emoji->is_string())
			m_UnicodeEmoji = emoji->get<std::string>();
		else if (emoji->is_null())
			m_UnicodeEmoji.clear();
	}
	bool managed = m_Managed;
	if (utils::TryGetJsonBool(data, "managed", managed, managed))
		m_Managed = managed;
	std::uint64_t flags = m_Flags;
	if (utils::TryGetJsonUInt(data, "flags", flags, flags))
		m_Flags = flags;
	if (json const *tags = utils::FindJsonValue(data, "tags"))
	{
		if (tags->is_object())
		{
			std::string dumped;
			if (utils::TryDumpJson(*tags, dumped))
				m_TagsJson = dumped;
		}
		else if (tags->is_null())
			m_TagsJson.clear();
	}

	if (!_valid)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't update role: invalid JSON: \"{}\"",
			utils::DumpJsonForLog(data));
	}
}


RoleId_t RoleManager::AllocateRoleId()
{
	// Monotonic counter: a freed id is not handed out again until the
	// counter wraps the whole positive cell range, so a stale PAWN id
	// cannot silently alias a different role (audit-threading #12).
	for (;;)
	{
		RoleId_t const id = m_NextRoleId;
		m_NextRoleId = (m_NextRoleId == std::numeric_limits<RoleId_t>::max())
			? 1 : static_cast<RoleId_t>(m_NextRoleId + 1);
		if (id != INVALID_ROLE_ID && m_Roles.find(id) == m_Roles.end())
			return id;
	}
}

RoleId_t RoleManager::AddRole(json const &data)
{
	Snowflake_t sfid;
	if (!utils::TryGetJsonString(data, "id", sfid)
		|| !utils::IsValidSnowflake(sfid))
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"invalid JSON: expected snowflake \"id\" in \"{}\"",
			utils::DumpJsonForLog(data));
		return INVALID_ROLE_ID;
	}

	Role_t const &existing = FindRoleById(sfid);
	if (existing)
	{
		// Refresh mutable fields: REST fetches and role-list
		// responses re-add already-cached roles, and the fresh
		// payload is newer than the cache (phase 2 member domain).
		// Partial payloads keep old values per-field in Update().
		existing->Update(data);
		return existing->GetPawnId();
	}

	RoleId_t const id = AllocateRoleId();
	auto const inserted = m_Roles.emplace(id, Role_t(new Role(id, data)));
	if (!inserted.second || !inserted.first->second)
	{
		Logger::Get()->Log(samplog_LogLevel::ERROR,
			"can't create role: duplicate key '{}'", id);
		return INVALID_ROLE_ID;
	}
	m_RoleIndex[sfid] = id;
	return id;
}

void RoleManager::RemoveRole(Role_t const &role)
{
	if (!role)
		return;
	auto const index_it = m_RoleIndex.find(role->GetId());
	if (index_it != m_RoleIndex.end()
		&& index_it->second == role->GetPawnId())
		m_RoleIndex.erase(index_it);
	m_Roles.erase(role->GetPawnId());
}

Role_t const &RoleManager::FindRole(RoleId_t id)
{
	static Role_t invalid_role;
	auto it = m_Roles.find(id);
	if (it == m_Roles.end())
		return invalid_role;
	return it->second;
}

Role_t const &RoleManager::FindRoleById(Snowflake_t const &sfid)
{
	static Role_t invalid_role;
	auto const index_it = m_RoleIndex.find(sfid);
	if (index_it != m_RoleIndex.end())
	{
		auto const it = m_Roles.find(index_it->second);
		if (it != m_Roles.end() && it->second
			&& it->second->GetId() == sfid)
			return it->second;
		// Stale index entry (should not happen; Add/Remove maintain
		// it): drop it and fall through to the linear scan so the
		// result stays correct instead of returning a wrong role.
		m_RoleIndex.erase(index_it);
	}
	for (auto const &g : m_Roles)
	{
		Role_t const &role = g.second;
		if (role && role->GetId() == sfid)
		{
			m_RoleIndex[sfid] = g.first; // self-heal the index
			return role;
		}
	}
	return invalid_role;
}
