#pragma once

#include "types.hpp"
#include "Singleton.hpp"
#include <string>
#include <vector>
#include <map>
#include <json.hpp>

// Discord component types as defined by the v10 API.
// We map every supported variant so the same enum can be used both
// inside message components (action rows) and inside modals.
enum class ComponentType
{
	ACTION_ROW         = 1,
	BUTTON             = 2,
	STRING_SELECT      = 3,
	TEXT_INPUT         = 4,
	USER_SELECT        = 5,
	ROLE_SELECT        = 6,
	MENTIONABLE_SELECT = 7,
	CHANNEL_SELECT     = 8,
	// Components V2 (message layout; additive, existing values kept).
	// These have no pawn-id Component objects: they are built as JSON
	// through the ComponentV2 builders below / DCC_Build* natives and
	// sent inside a components array with the IS_COMPONENTS_V2 flag
	// (1<<15) on the message / interaction response data.
	SECTION            = 9,
	TEXT_DISPLAY       = 10,
	THUMBNAIL          = 11,
	MEDIA_GALLERY      = 12,
	FILE               = 13,
	SEPARATOR          = 14,
	CONTAINER          = 17,
	// Used inside modals to wrap selects / file uploads
	LABEL              = 18,
	FILE_UPLOAD        = 19
};

enum class ButtonStyle
{
	PRIMARY   = 1,
	SECONDARY = 2,
	SUCCESS   = 3,
	DANGER    = 4,
	LINK      = 5
};

enum class TextInputStyle
{
	SHORT     = 1,
	PARAGRAPH = 2
};

class Component
{
public:
	Component(ComponentId_t id, ComponentType type) : m_ID(id), m_Type(type) {}
	virtual ~Component() = default;

	virtual nlohmann::json ToJson() const = 0;

	// Validate the component, returns true when payload is well-formed.
	// On failure the implementation should log an error explaining why
	// the component is rejected so the cause is visible to the caller.
	virtual bool Validate() const { return true; }

	ComponentId_t GetID()   const { return m_ID; }
	ComponentType GetType() const { return m_Type; }

protected:
	ComponentId_t m_ID = INVALID_COMPONENT_ID;
	ComponentType m_Type = ComponentType::ACTION_ROW;
};


// ---------------------- Button ----------------------
class Button : public Component
{
public:
	Button(ComponentId_t id, std::string text, ButtonStyle style,
		std::string custom_id, std::string url, bool disabled, EmojiId_t emoji);

	nlohmann::json ToJson() const override;
	bool Validate() const override;

private:
	std::string m_Text;
	ButtonStyle m_Style = ButtonStyle::PRIMARY;
	std::string m_CustomID;
	std::string m_URL;
	bool        m_Disabled = false;
	EmojiId_t   m_Emoji = INVALID_EMOJI_ID;
};


// ---------------------- Select Menu ----------------------
struct SelectOption
{
	std::string label;
	std::string value;
	std::string description;
	EmojiId_t   emoji = INVALID_EMOJI_ID;
	bool        is_default = false;
};

class SelectMenu : public Component
{
public:
	SelectMenu(ComponentId_t id, ComponentType type,
		std::string custom_id, std::string placeholder,
		int min_values, int max_values, bool disabled);

	void AddOption(std::string label, std::string value,
		std::string description, EmojiId_t emoji, bool is_default);
	std::size_t GetOptionCount() const { return m_Options.size(); }

	nlohmann::json ToJson() const override;
	bool Validate() const override;

private:
	std::string m_CustomID;
	std::string m_Placeholder;
	int  m_MinValues = 0;
	int  m_MaxValues = 1;
	bool m_Disabled = false;
	std::vector<SelectOption> m_Options;
};


// ---------------------- Text Input ----------------------
// Lives as a real Component now, so it can be added to a Modal or referenced
// from a Label wrapper. Persists in the same ComponentManager id space.
class TextInput : public Component
{
public:
	TextInput(ComponentId_t id, std::string custom_id, TextInputStyle style,
		std::string label, int min_length, int max_length, bool required,
		std::string value, std::string placeholder);

	nlohmann::json ToJson() const override;
	bool Validate() const override;

	std::string const& GetCustomID() const { return m_CustomID; }
	std::string const& GetLabel()    const { return m_Label; }

private:
	std::string    m_CustomID;
	TextInputStyle m_Style = TextInputStyle::SHORT;
	std::string    m_Label;
	int            m_MinLength = -1; // -1 = unset, omitted from JSON
	int            m_MaxLength = -1;
	bool           m_Required = true;
	std::string    m_Value;
	std::string    m_Placeholder;
};


// ---------------------- File Upload (modal only) ----------------------
class FileUpload : public Component
{
public:
	FileUpload(ComponentId_t id, std::string custom_id,
		int min_values, int max_values, bool required);

	nlohmann::json ToJson() const override;
	bool Validate() const override;

	std::string const& GetCustomID() const { return m_CustomID; }

private:
	std::string m_CustomID;
	int  m_MinValues = 0;
	int  m_MaxValues = 1;
	bool m_Required = true;
};


// ---------------------- Action Row ----------------------
class ActionRow
{
public:
	ActionRow(ActionRowId_t id) : m_ID(id) {}

	void AddComponent(ComponentId_t component);
	nlohmann::json ToJson() const;
	bool Validate() const;

	ActionRowId_t GetID() const { return m_ID; }
	std::vector<ComponentId_t> const& GetComponents() const { return m_Components; }

private:
	ActionRowId_t m_ID = INVALID_ACTION_ROW_ID;
	std::vector<ComponentId_t> m_Components;
};


// ---------------------- Manager ----------------------
class ComponentManager : public Singleton<ComponentManager>
{
	friend class Singleton<ComponentManager>;
public:
	ComponentId_t CreateButton(std::string text, ButtonStyle style,
		std::string custom_id, std::string url, bool disabled, EmojiId_t emoji);

	ComponentId_t CreateSelectMenu(ComponentType type, std::string custom_id,
		std::string placeholder, int min_values, int max_values, bool disabled);

	bool AddSelectMenuOption(ComponentId_t menu, std::string label, std::string value,
		std::string description, EmojiId_t emoji, bool is_default);

	ComponentId_t CreateTextInput(std::string custom_id, TextInputStyle style,
		std::string label, int min_length, int max_length, bool required,
		std::string value, std::string placeholder);

	ComponentId_t CreateFileUpload(std::string custom_id,
		int min_values, int max_values, bool required);

	ActionRowId_t CreateActionRow();
	bool AddComponentToActionRow(ActionRowId_t row, ComponentId_t component);

	Component_t const& FindComponent(ComponentId_t id);
	ActionRow_t const& FindActionRow(ActionRowId_t id);

	void Initialize() {}

private:
	std::map<ComponentId_t, Component_t> m_Components;
	std::map<ActionRowId_t, ActionRow_t> m_ActionRows;
	ComponentId_t m_NextComponentID = 1;
	ActionRowId_t m_NextActionRowID = 1;
};

// Components V2 JSON builders (phase 2). Each validates its inputs
// against the documented Discord limits and, on success, fills `out`
// with the component object; on failure returns false and sets
// `error` to a human-readable reason (no logging here, the caller
// logs). Nested components are passed as already-built JSON (from
// these builders or hand-written), so composition is string/JSON
// based rather than pawn-id based. Discord still validates the
// whole tree on send; these checks only catch the common mistakes
// locally (wrong type ids, oversize text, too many children).
namespace ComponentV2
{
	// {"type":10,"content":...} -- content 1..4000 chars.
	bool BuildTextDisplay(std::string const &content,
		nlohmann::json &out, std::string &error);
	// {"type":14,"divider":bool,"spacing":1|2}
	bool BuildSeparator(bool divider, int spacing,
		nlohmann::json &out, std::string &error);
	// {"type":11,"media":{"url":...}} -- accessory of a section.
	bool BuildThumbnail(std::string const &url,
		std::string const &description, bool spoiler,
		nlohmann::json &out, std::string &error);
	// {"type":12,"items":[...]} -- items_json is a JSON array of
	// 1..10 {"media":{"url":...},"description"?,"spoiler"?}.
	bool BuildMediaGallery(std::string const &items_json,
		nlohmann::json &out, std::string &error);
	// {"type":13,"file":{"url":"attachment://..."}} -- the file
	// itself must be uploaded with the message (multipart); this
	// only builds the component referencing it.
	bool BuildFile(std::string const &url, bool spoiler,
		nlohmann::json &out, std::string &error);
	// {"type":9,"components":[1..3 text displays],
	//  "accessory":{thumbnail or button}}
	bool BuildSection(std::string const &components_json,
		std::string const &accessory_json,
		nlohmann::json &out, std::string &error);
	// {"type":17,"components":[...]} -- accent_color -1 = none,
	// otherwise 0x000000..0xFFFFFF.
	bool BuildContainer(std::string const &components_json,
		int accent_color, bool spoiler,
		nlohmann::json &out, std::string &error);
}
