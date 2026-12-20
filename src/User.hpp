#pragma once

#include "Singleton.hpp"
#include "types.hpp"

#include <string>
#include <atomic>
#include <cstddef>
#include <list>
#include <map>
#include <unordered_map>

#include <json.hpp>


using json = nlohmann::json;


class User
{
public:
	User(UserId_t pawn_id, json const &data);
	~User() = default;

private:
	const UserId_t m_PawnId;

	Snowflake_t m_Id;

	std::string
		m_Username,
		m_Discriminator;

	bool
		m_IsBot = false,
		m_IsVerified = false;

	bool _valid = false;

public:
	inline UserId_t GetPawnId() const
	{
		return m_PawnId;
	}
	inline Snowflake_t const &GetId() const
	{
		return m_Id;
	}
	inline std::string const &GetUsername() const
	{
		return m_Username;
	}
	inline std::string const &GetDiscriminator() const
	{
		return m_Discriminator;
	}
	inline bool IsBot() const
	{
		return m_IsBot;
	}
	inline bool IsVerified() const
	{
		return m_IsVerified;
	}

	inline bool IsValid() const
	{
		return _valid;
	}
	inline operator bool() const
	{
		return IsValid();
	}

	void Update(json const &data, bool in_dispatch = false);
};


class UserManager : public Singleton<UserManager>
{
	friend class Singleton<UserManager>;
private:
	UserManager() = default;
	~UserManager() = default;

private:
	const unsigned int m_InitValue = 1;
	std::atomic<unsigned int> m_Initialized{ 0 };

	// Soft cap on cached users (audit-threading #11): beyond this the
	// least-recently-used non-bot users are evicted. Guild member lists
	// keep only the pawn id, so an evicted member simply looks like an
	// unknown user to the natives (they already handle INVALID_USER_ID)
	// and is re-added on the next event that carries the user object.
	static const std::size_t kMaxCachedUsers = 50000;

	std::map<UserId_t, User_t> m_Users; //PAWN user-id to user map
	// Snowflake -> pawn id index so FindUserById is O(1) instead of a
	// linear string-compare scan over every cached user (#15).
	std::unordered_map<Snowflake_t, UserId_t> m_UsersBySnowflake;
	// LRU order, front = most recently used. Only touched on the main
	// thread together with the caches above (see User.cpp threading note).
	std::list<UserId_t> m_LruOrder;
	std::unordered_map<UserId_t, std::list<UserId_t>::iterator> m_LruPos;
	// Monotonic pawn ids (#12): never reuse a freed id until wrap, so a
	// stale id held by a gamemode cannot silently point at another user.
	UserId_t m_NextUserId = 1;
	std::atomic<bool> m_HandlersRegistered{ false };

	void TouchUser(UserId_t id);
	void EvictOverflow(UserId_t protected_id);


public:
	void Initialize();
	bool IsInitialized();

	UserId_t AddUser(json const &data);

	User_t const &FindUser(UserId_t id);
	User_t const &FindUserByName(std::string const &name, std::string const &discriminator);
	User_t const &FindUserById(Snowflake_t const &sfid);
};
