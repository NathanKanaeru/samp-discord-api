#pragma once

#include "Singleton.hpp"
#include "types.hpp"

#include <string>
#include <unordered_map>

#include <json.hpp>


using json = nlohmann::json;


class Role
{
public:
	Role(RoleId_t pawn_id, json const &data);
	~Role() = default;

private:
	const RoleId_t m_PawnId;

	Snowflake_t m_Id;

	std::string m_Name;
	unsigned int m_Color = 0;
	bool m_Hoist = false;
	unsigned int m_Position = 0;
	unsigned long long int m_Permissions = 0;
	bool m_Mentionable = false;
	// Fields the original surface did not store (phase 2 member
	// domain). Empty string = absent/null on Discord's side;
	// m_TagsJson is the compact JSON dump of the role "tags" object
	// ("" when absent), m_Flags the DCC_ROLE_FLAG_* bitfield.
	std::string m_Icon;
	std::string m_UnicodeEmoji;
	bool m_Managed = false;
	unsigned long long int m_Flags = 0;
	std::string m_TagsJson;

	bool _valid = false;

public:
	inline RoleId_t GetPawnId() const
	{
		return m_PawnId;
	}
	inline Snowflake_t const &GetId() const
	{
		return m_Id;
	}
	inline std::string const &GetName() const
	{
		return m_Name;
	}
	inline unsigned int GetColor() const
	{
		return m_Color;
	}
	inline bool IsHoist() const
	{
		return m_Hoist;
	}
	inline unsigned int GetPosition() const
	{
		return m_Position;
	}
	inline decltype(m_Permissions) GetPermissions() const
	{
		return m_Permissions;
	}
	inline bool IsMentionable() const
	{
		return m_Mentionable;
	}
	inline std::string const &GetIcon() const
	{
		return m_Icon;
	}
	inline std::string const &GetUnicodeEmoji() const
	{
		return m_UnicodeEmoji;
	}
	inline bool IsManaged() const
	{
		return m_Managed;
	}
	inline decltype(m_Flags) GetFlags() const
	{
		return m_Flags;
	}
	inline std::string const &GetTagsJson() const
	{
		return m_TagsJson;
	}

	inline bool IsValid() const
	{
		return _valid;
	}
	inline operator bool() const
	{
		return IsValid();
	}

	void Update(json const &data);
};


class RoleManager : public Singleton<RoleManager>
{
	friend class Singleton<RoleManager>;
private:
	RoleManager() = default;
	~RoleManager() = default;

private:
	std::map<RoleId_t, Role_t> m_Roles; //PAWN role-id to actual role map
	// Secondary index snowflake -> PAWN id for FindRoleById
	// (audit-threading #15), kept in sync by AddRole/RemoveRole.
	std::unordered_map<Snowflake_t, RoleId_t> m_RoleIndex;
	// Monotonic PAWN id source (audit-threading #12).
	RoleId_t m_NextRoleId = 1;

public:
	RoleId_t AddRole(json const &data);
	void RemoveRole(Role_t const &role);

	Role_t const &FindRole(RoleId_t id);
	Role_t const &FindRoleById(Snowflake_t const &sfid);

private:
	RoleId_t AllocateRoleId();
};
