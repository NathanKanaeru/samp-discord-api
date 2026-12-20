#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <functional>
#include <list>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>
#include <cstring>
#include <iterator>

// Defined in main.cpp; declared here (same type as logprintf_t in
// sdk.hpp) so this header stays includable without the SDK headers.
extern void (*logprintf)(const char *format, ...);

namespace pawn_cb
{
	namespace _internal
	{
		// Registry of currently loaded AMX instances.
		//
		// Each registration gets a monotonically increasing generation
		// number. A prepared Callback stores (AMX*, generation, name)
		// and Execute() only runs if that exact registration is still
		// alive, re-resolving the public index by name at execution
		// time. That closes three holes of the old raw (AMX*, index)
		// pair:
		//  - gamemode/filterscript unload (gmx, restart) while a
		//    Discord request is in flight: the callback is dropped
		//    instead of amx_Exec()ing freed memory;
		//  - ABA: a new script reusing the same AMX* address does not
		//    inherit the old script's pending callbacks (generation
		//    differs);
		//  - public index shifts after a reload.
		class Manager
		{
		public: // singleton
			static Manager &Get()
			{
				static Manager instance;
				return instance;
			}

		private: //constructor / destructor
			Manager() = default;
			~Manager() = default;

		private: //variables
			mutable std::mutex _mutex;
			std::unordered_map<AMX *, std::uint64_t> _amxInstances;
			std::uint64_t _nextGeneration = 1;

		public: //functions
			inline void AddAmx(AMX *amx)
			{
				if (amx == nullptr)
					return;
				std::lock_guard<std::mutex> lock(_mutex);
				if (_amxInstances.count(amx) == 0)
					_amxInstances[amx] = _nextGeneration++;
			}
			inline void RemoveAmx(AMX *amx)
			{
				std::lock_guard<std::mutex> lock(_mutex);
				_amxInstances.erase(amx);
			}

			inline bool IsValidAmx(AMX *amx) const
			{
				std::lock_guard<std::mutex> lock(_mutex);
				return _amxInstances.count(amx) == 1;
			}
			// Generation of the current registration, 0 if not loaded.
			inline std::uint64_t GenerationOf(AMX *amx) const
			{
				std::lock_guard<std::mutex> lock(_mutex);
				auto it = _amxInstances.find(amx);
				return it == _amxInstances.end() ? 0 : it->second;
			}
			inline bool IsValidAmx(AMX *amx, std::uint64_t generation) const
			{
				if (generation == 0)
					return false;
				std::lock_guard<std::mutex> lock(_mutex);
				auto it = _amxInstances.find(amx);
				return it != _amxInstances.end() && it->second == generation;
			}
			inline std::size_t Count() const
			{
				std::lock_guard<std::mutex> lock(_mutex);
				return _amxInstances.size();
			}
			// Iterates over a snapshot: func may load/unload scripts
			// (e.g. a forward that restarts the gamemode) without
			// invalidating the iteration.
			inline void ForEach(std::function<bool(AMX *)> func)
			{
				std::vector<AMX *> snapshot;
				{
					std::lock_guard<std::mutex> lock(_mutex);
					snapshot.reserve(_amxInstances.size());
					for (auto const &entry : _amxInstances)
						snapshot.push_back(entry.first);
				}
				for (auto *a : snapshot)
					if (!func(a))
						return;
			}
		};

		inline void LogSampled(std::atomic<unsigned long long> &counter,
			const char *what, const char *name)
		{
			unsigned long long const count =
				counter.fetch_add(1, std::memory_order_relaxed) + 1;
			if (logprintf != nullptr && (count <= 4 || (count % 256) == 0))
				logprintf(" >> discord-connector: %s '%s' (total %llu)",
					what, name != nullptr ? name : "?", count);
		}
	}

	inline void AddAmx(AMX *amx)
	{
		_internal::Manager::Get().AddAmx(amx);
	}
	inline void RemoveAmx(AMX *amx)
	{
		_internal::Manager::Get().RemoveAmx(amx);
	}
	inline bool IsValidAmx(AMX *amx)
	{
		return _internal::Manager::Get().IsValidAmx(amx);
	}
	inline std::size_t AmxCount()
	{
		return _internal::Manager::Get().Count();
	}

	class Error
	{
		friend class Callback;
	public:
		enum class Type
		{
			NONE,
			INVALID_AMX,
			INVALID_PARAMETERS,
			INVALID_PARAM_COUNT,
			INVALID_FORMAT_SPECIFIER,
			EMPTY_NAME,
			NAME_TOO_LONG,
			NOT_FOUND,
			EXPECTED_ARRAY_SIZE,
			INVALID_ARRAY_SIZE,
			NO_ARRAY_SIZE,
		};

	public:
		Error() : _type(Type::NONE) { }
		~Error() = default;

	private:
		Type _type;

		void set(Type type)
		{
			_type = type;
		}

		void reset()
		{
			set(Type::NONE);
		}

	public:
		Type get() const
		{
			return _type;
		}
		operator Type() const
		{
			return get();
		}
		operator bool() const
		{
			return get() != Type::NONE;
		}
	};

	using Callback_t = std::shared_ptr<class Callback>;
	class Callback
	{
	private:
		class Param
		{
			friend class ::pawn_cb::Callback;
		public:
			enum class Type
			{
				INVALID,
				CELL,
				STRING,
				ARRAY,
				REFERENCE,
			};

		private:
			Type _type;

			union
			{
				cell Cell;
				std::string String;
				std::vector<cell> Array;
				cell *Reference;
			};

			void DestroyCurrent()
			{
				if (_type == Type::STRING)
					String.~basic_string();
				else if (_type == Type::ARRAY)
					Array.~vector();
				_type = Type::INVALID;
			}
			// Take over rhs's payload; rhs is left INVALID so its
			// destructor frees nothing (no leak, no double-free).
			void MoveFrom(Param &&rhs)
			{
				_type = rhs._type;
				switch (_type)
				{
				case Type::CELL:
					Cell = rhs.Cell;
					break;
				case Type::STRING:
					new(&String) std::string(std::move(rhs.String));
					break;
				case Type::ARRAY:
					new(&Array) std::vector<cell>(std::move(rhs.Array));
					break;
				case Type::REFERENCE:
					Reference = rhs.Reference;
					break;
				case Type::INVALID:
					break;
				}
				rhs.DestroyCurrent();
			}

		public:
			Param() : _type(Type::INVALID) { }
			template<typename T, typename std::enable_if<
				std::is_arithmetic<T>::value, cell>::type = 0>
				Param(T value) :
				_type(Type::CELL),
				Cell(static_cast<cell>(std::is_floating_point<T>::value ? amx_ftoc(value) : value))
			{ }
			Param(const char *value) :
				_type(Type::STRING)
			{
				new(&String) std::string(value != nullptr ? value : "");
			}
			Param(std::string &&value) :
				_type(Type::STRING)
			{
				new(&String) std::string(std::move(value));
			}

			template<typename T, typename std::enable_if<
				std::is_arithmetic<T>::value, cell>::type = 0>
				Param(std::vector<T> const &value) :
				_type(Type::ARRAY)
			{
				new(&Array) std::vector<cell>();
				Array.reserve(value.size());
				std::transform(value.begin(), value.end(), std::back_inserter(Array),
					[](T const &v) {
					return std::is_floating_point<T>::value ? amx_ftoc(v) : static_cast<cell>(v);
				});
			}
			Param(cell *array, size_t size) :
				_type(Type::ARRAY)
			{
				new(&Array) std::vector<cell>();
				if (array != nullptr && size != 0)
					Array.assign(array, array + size);
			}
			Param(cell *ref) :
				_type(Type::REFERENCE),
				Reference(ref)
			{ }

			Param(Param const &rhs) = delete;
			Param &operator=(Param const &rhs) = delete;
			Param(Param &&rhs) : _type(Type::INVALID)
			{
				MoveFrom(std::move(rhs));
			}
			Param &operator=(Param &&rhs)
			{
				if (this != &rhs)
				{
					DestroyCurrent();
					MoveFrom(std::move(rhs));
				}
				return *this;
			}

			// Returns false if the value could not be pushed (AMX
			// heap/stack exhausted, bad reference); the caller must
			// then abort the execution instead of running the public
			// with garbage arguments.
			bool Push(AMX *amx, cell &push_addr)
			{
				cell tmp = -1;
				switch (_type)
				{
				case Type::CELL:
					return amx_Push(amx, Cell) == AMX_ERR_NONE;
				case Type::STRING:
					if (amx_PushString(amx, &tmp, nullptr, String.c_str(), 0, 0)
						!= AMX_ERR_NONE)
						return false;
					if (push_addr < 0)
						push_addr = tmp;
					return true;
				case Type::ARRAY:
				{
					static cell const dummy = 0;
					cell const *data = Array.empty() ? &dummy : Array.data();
					if (amx_PushArray(amx, &tmp, nullptr,
							const_cast<cell *>(data),
							static_cast<int>(Array.size())) != AMX_ERR_NONE)
						return false;
					if (push_addr < 0)
						push_addr = tmp;
					return true;
				}
				case Type::REFERENCE:
					if (Reference == nullptr)
						return false;
					return amx_PushAddress(amx, Reference) == AMX_ERR_NONE;
				case Type::INVALID:
					return false;
				}
				return false;
			}

		public:
			~Param()
			{
				DestroyCurrent();
			}
		};

	private: //type definitions
		using ParamList_t = std::list<Param>;

	private: //constructor / destructor
		Callback(AMX *amx, std::uint64_t generation, std::string name,
			ParamList_t &&params) :
			_amx(amx),
			_generation(generation),
			_name(std::move(name)),
			_params(std::move(params))
		{ }

	public:
		~Callback() = default;

	private: //variables
		AMX *_amx = nullptr;
		std::uint64_t _generation = 0;
		std::string _name;

		ParamList_t _params;

	public: //functions
		bool Execute(cell &ret_val)
		{
			ret_val = 0;
			// Script unloaded (or replaced) since Prepare(): drop
			// the callback instead of executing freed memory.
			if (!_internal::Manager::Get().IsValidAmx(_amx, _generation))
			{
				static std::atomic<unsigned long long> dropped{ 0 };
				_internal::LogSampled(dropped,
					"dropping callback for unloaded script", _name.c_str());
				return false;
			}
			int cb_idx = -1;
			if (amx_FindPublic(_amx, _name.c_str(), &cb_idx) != AMX_ERR_NONE
				|| cb_idx < 0)
			{
				static std::atomic<unsigned long long> missing{ 0 };
				_internal::LogSampled(missing,
					"callback public not found", _name.c_str());
				return false;
			}

			cell amx_address = -1;
			cell const saved_stk = _amx->stk;
			for (auto &p : _params)
			{
				if (!p.Push(_amx, amx_address))
				{
					// Undo the partial pushes so the AMX stack/heap
					// are left exactly as found.
					_amx->stk = saved_stk;
					if (amx_address >= 0)
						amx_Release(_amx, amx_address);
					static std::atomic<unsigned long long> failed{ 0 };
					_internal::LogSampled(failed,
						"failed to push callback arguments for", _name.c_str());
					return false;
				}
			}

			int error = amx_Exec(_amx, &ret_val, cb_idx);

			if (amx_address >= 0)
				amx_Release(_amx, amx_address);
			return error == AMX_ERR_NONE;
		}
		bool Execute()
		{
			cell unused;
			return Execute(unused);
		}

	private:
		template<typename T, typename... Tv>
		static void AddArgs(ParamList_t &list, T value, Tv&&... tail)
		{
			list.emplace_front(std::move(value));
			AddArgs(list, std::forward<Tv>(tail)...);
		}

		static void AddArgs(ParamList_t &list)
		{
			(void)list; // unused
		}

		static bool DoBasicInit(Error &error, AMX *amx, const char *name,
			std::uint64_t &generation)
		{
			error.reset();
			generation = 0;

			if (amx == nullptr)
			{
				error.set(Error::Type::INVALID_AMX);
				return false;
			}

			if (name == nullptr || strlen(name) == 0)
			{
				error.set(Error::Type::EMPTY_NAME);
				return false;
			}

			if (strlen(name) > 31)
			{
				error.set(Error::Type::NAME_TOO_LONG);
				return false;
			}

			generation = _internal::Manager::Get().GenerationOf(amx);
			if (generation == 0)
			{
				error.set(Error::Type::INVALID_AMX);
				return false;
			}

			int cb_idx = -1;
			if (amx_FindPublic(amx, name, &cb_idx) != AMX_ERR_NONE || cb_idx < 0)
			{
				error.set(Error::Type::NOT_FOUND);
				return false;
			}

			return true;
		}

	public: //factory functions
		template<typename... Tv>
		static Callback_t Prepare(Error &error, AMX *amx, const char *name, Tv&&... params)
		{
			std::uint64_t generation;
			if (!DoBasicInit(error, amx, name, generation))
				return nullptr;

			ParamList_t param_list;
			AddArgs(param_list, std::forward<Tv>(params)...);

			return Callback_t(new Callback(amx, generation, name,
				std::move(param_list)));
		}

		static Callback_t Prepare(AMX *amx, const char *name, const char *format,
			cell *params, cell param_offset, Error &error)
		{
			std::uint64_t generation;
			if (!DoBasicInit(error, amx, name, generation))
				return nullptr;

			if (params == nullptr || param_offset < 1)
			{
				error.set(Error::Type::INVALID_PARAMETERS);
				return nullptr;
			}
			// params[0] is the byte count of the native's arguments.
			cell const total_params = params[0] / static_cast<cell>(sizeof(cell));
			if (total_params < 0 || param_offset - 1 > total_params)
			{
				error.set(Error::Type::INVALID_PARAM_COUNT);
				return nullptr;
			}

			const size_t num_params = (format == nullptr) ? 0 : strlen(format);
			if (static_cast<size_t>(total_params - (param_offset - 1)) != num_params)
			{
				error.set(Error::Type::INVALID_PARAM_COUNT);
				return nullptr;
			}

			ParamList_t param_list;
			if (num_params != 0)
			{
				cell param_idx = 0;
				cell *address_ptr = nullptr;
				cell *array_addr_ptr = nullptr;
				const char *fmt = format;

				do
				{
					if (array_addr_ptr != nullptr && (*fmt) != 'd' && (*fmt) != 'i')
					{
						error.set(Error::Type::EXPECTED_ARRAY_SIZE);
						return nullptr;
					}

					switch (*fmt)
					{
					case 'd': //decimal
					case 'i': //integer
					{
						if (amx_GetAddr(amx, params[param_offset + param_idx],
								&address_ptr) != AMX_ERR_NONE
							|| address_ptr == nullptr)
						{
							error.set(Error::Type::INVALID_PARAMETERS);
							return nullptr;
						}
						cell value = *address_ptr;
						if (array_addr_ptr != nullptr)
						{
							// Sanity cap: a bogus size would copy
							// megabytes out of the AMX data segment.
							if (value <= 0 || value > (1 << 20))
							{
								error.set(Error::Type::INVALID_ARRAY_SIZE);
								return nullptr;
							}

							param_list.emplace_front(array_addr_ptr,
								static_cast<size_t>(value));
							array_addr_ptr = nullptr;
						}

						param_list.emplace_front(value);
					}
					break;
					case 'f': //float
					case 'b': //bool
						if (amx_GetAddr(amx, params[param_offset + param_idx],
								&address_ptr) != AMX_ERR_NONE
							|| address_ptr == nullptr)
						{
							error.set(Error::Type::INVALID_PARAMETERS);
							return nullptr;
						}
						param_list.emplace_front(*address_ptr);
						break;
					case 's': //string
						param_list.emplace_front(
							amx_GetCppString(amx, params[param_offset + param_idx]));
						break;
					case 'a': //array
						if (amx_GetAddr(amx, params[param_offset + param_idx],
								&array_addr_ptr) != AMX_ERR_NONE
							|| array_addr_ptr == nullptr)
						{
							error.set(Error::Type::INVALID_PARAMETERS);
							return nullptr;
						}
						break;
					case 'r': //reference
						if (amx_GetAddr(amx, params[param_offset + param_idx],
								&address_ptr) != AMX_ERR_NONE
							|| address_ptr == nullptr)
						{
							error.set(Error::Type::INVALID_PARAMETERS);
							return nullptr;
						}
						param_list.emplace_front(address_ptr);
						break;
					default:
						error.set(Error::Type::INVALID_FORMAT_SPECIFIER);
						return nullptr;
					}
					param_idx++;
				} while (*(++fmt) != '\0');

				if (array_addr_ptr != nullptr)
				{
					error.set(Error::Type::NO_ARRAY_SIZE);
					return nullptr;
				}
			}

			return Callback_t(new Callback(amx, generation, name,
				std::move(param_list)));
		}

		template<typename... Tv>
		static bool Call(Error &error, AMX *amx, cell &ret_val, const char *name, Tv&&... params)
		{
			std::uint64_t generation;
			if (!DoBasicInit(error, amx, name, generation))
				return false;

			ParamList_t param_list;
			AddArgs(param_list, std::forward<Tv>(params)...);

			Callback cb(amx, generation, name, std::move(param_list));
			return cb.Execute(ret_val);
		}

		template<typename... Tv>
		static bool Call(Error &error, AMX *amx, const char *name, Tv&&... params)
		{
			cell unused;
			return Call(error, amx, unused, name, std::forward<Tv>(params)...);
		}

		template<typename... Tv>
		static bool CallFirst(Error &error, cell &ret_val, const char *name, Tv&&... params)
		{
			bool success = false;
			bool found_anywhere = false;
			_internal::Manager::Get().ForEach([&](AMX *amx)
			{
				bool res = Call(error, amx, ret_val, name, params...);
				if (error == Error::Type::NOT_FOUND)
					return true; // continue / skip
				found_anywhere = true;

				if (error || !res)
					return false; // break

				// callback was successfully called, stop lookup and break out of loop
				success = true;
				return false; // break
			});
			if (!found_anywhere && name != nullptr)
			{
				// A forward nobody implements used to vanish silently;
				// warn once per name so a typo'd forward is visible
				// without spamming per event.
				static std::mutex warned_mutex;
				static std::unordered_set<std::string> warned;
				bool first = false;
				{
					std::lock_guard<std::mutex> lock(warned_mutex);
					first = warned.insert(name).second;
				}
				if (first && logprintf != nullptr)
					logprintf(" >> discord-connector: forward '%s' is not "
						"implemented by any loaded script", name);
			}
			return success;
		}

		template<typename... Tv>
		static bool CallFirst(Error &error, const char *name, Tv&&... params)
		{
			cell unused;
			return CallFirst(error, unused, name, std::forward<Tv>(params)...);
		}
	};
}
