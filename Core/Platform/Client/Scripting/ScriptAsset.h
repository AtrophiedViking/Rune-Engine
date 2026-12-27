#pragma once
#include "../Assets/AssetTypes.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Rune
{
	// Script files are plain Lua files under <project>/Assets/Scripts and are
	// executed by LuaScriptRuntime (sol2). Node-graph scripts are also stored as
	// .lua files: a comment header carries the graph layout and the generated Lua
	// below it runs through the same Lua VM and hot-reload pipeline.
	enum class ScriptKind : std::uint8_t
	{
		Lua = 0,
		NodeGraph = 1,
	};

	const char* ScriptKindName(ScriptKind kind);

	struct ScriptNode
	{
		std::uint32_t Id = 0;
		std::string Type = "On Start";
		std::string Title = "On Start";
		glm::vec2 Position{ 0.0f, 0.0f };
		std::vector<std::string> Inputs;
		std::vector<std::string> Outputs;
		std::string Text; // Node parameter / message / literal payload.
	};

	struct ScriptLink
	{
		std::uint32_t FromNode = 0;
		int FromPin = 0; // output pin index on FromNode
		std::uint32_t ToNode = 0;
		int ToPin = 0;   // input pin index on ToNode
	};

	struct ScriptAsset
	{
		AssetId Id = INVALID_ASSET_ID;
		bool Alive = true;
		std::string Name = "Script";
		ScriptKind Kind = ScriptKind::Lua;
		std::string Source;
		std::vector<ScriptNode> Nodes;
		std::vector<ScriptLink> Links;
		std::filesystem::path SourcePath; // Backing .lua file, when known.
		bool Dirty = false;               // Edited in memory, not yet written to disk.
	};

	// Sanitizes a script name into a file stem (alphanumeric, '-', '_').
	std::string ScriptStemGet(const std::string& name);
	std::string ScriptDefaultSourceGet(const std::string& name);

	// Node graph authoring helpers.
	const std::vector<std::string>& ScriptNodeTypesGet();
	ScriptNode ScriptNodeCreate(std::uint32_t id, const std::string& type, const glm::vec2& position);
	// Generates a Lua script from the node graph, using the same rune.* API and
	// lifecycle table as hand-written Lua scripts.
	std::string ScriptNodeGraphSourceGenerate(const ScriptAsset& script);
	// Regenerates ScriptAsset::Source for a node graph script.
	void ScriptNodeGraphSourceSync(ScriptAsset& script);

	bool ScriptFileWrite(const std::filesystem::path& path, const ScriptAsset& script, std::string& error);
	bool ScriptFileRead(const std::filesystem::path& path, ScriptAsset& script, std::string& error);
}
