#include "ScriptAsset.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace Rune
{
	namespace
	{
		constexpr const char* NodeGraphBeginMarker = "-- RUNE_NODE_GRAPH_BEGIN";
		constexpr const char* NodeGraphEndMarker = "-- RUNE_NODE_GRAPH_END";

		struct NodeTemplate
		{
			const char* Type;
			const char* DefaultText;
			std::vector<const char*> Inputs;
			std::vector<const char*> Outputs;
		};

		const std::vector<NodeTemplate>& NodeTemplatesGet()
		{
			static const std::vector<NodeTemplate> templates = {
				{ "On Start", "", {}, { "Flow" } },
				{ "On Update", "", {}, { "Flow", "Delta Time" } },
				{ "On Destroy", "", {}, { "Flow" } },
				{ "Log", "Hello from script", { "Flow" }, { "Flow" } },
				{ "Translate", "0, 0.1, 0", { "Flow", "Vector" }, { "Flow" } },
				{ "Rotate", "0, 90, 0", { "Flow", "Vector" }, { "Flow" } },
				{ "Set Position", "0, 0, 0", { "Flow", "Vector" }, { "Flow" } },
				{ "Set Rotation", "0, 0, 0", { "Flow", "Vector" }, { "Flow" } },
				{ "Set Scale", "1, 1, 1", { "Flow", "Vector" }, { "Flow" } },
				{ "Branch", "", { "Flow", "Condition" }, { "True", "False" } },
				{ "Number", "0", {}, { "Value" } },
				{ "Vector", "0, 0, 0", {}, { "Value" } },
			};
			return templates;
		}

		std::vector<std::string> JsonStringArray(const nlohmann::json& value, const char* key)
		{
			std::vector<std::string> result;
			const auto it = value.find(key);
			if (it == value.end() || !it->is_array())
				return result;
			for (const nlohmann::json& item : *it)
			{
				if (item.is_string())
					result.push_back(item.get<std::string>());
			}
			return result;
		}

		nlohmann::json StringArrayJson(const std::vector<std::string>& values)
		{
			nlohmann::json array = nlohmann::json::array();
			for (const std::string& value : values)
				array.push_back(value);
			return array;
		}

		void LoadGraphArrays(const nlohmann::json& root, ScriptAsset& loaded)
		{
			if (const auto nodesIt = root.find("nodes"); nodesIt != root.end() && nodesIt->is_array())
			{
				for (const nlohmann::json& item : *nodesIt)
				{
					if (!item.is_object())
						continue;
					ScriptNode node;
					node.Id = item.value("id", std::uint32_t{ 0 });
					node.Type = item.value("type", std::string("Node"));
					node.Title = item.value("title", node.Type);
					if (const auto positionIt = item.find("position");
						positionIt != item.end() && positionIt->is_array() && positionIt->size() >= 2)
					{
						node.Position.x = (*positionIt)[0].get<float>();
						node.Position.y = (*positionIt)[1].get<float>();
					}
					node.Inputs = JsonStringArray(item, "inputs");
					node.Outputs = JsonStringArray(item, "outputs");
					node.Text = item.value("text", std::string());
					if (node.Id == 0)
						node.Id = static_cast<std::uint32_t>(loaded.Nodes.size() + 1);
					loaded.Nodes.push_back(std::move(node));
				}
			}
			if (const auto linksIt = root.find("links"); linksIt != root.end() && linksIt->is_array())
			{
				for (const nlohmann::json& item : *linksIt)
				{
					if (!item.is_object())
						continue;
					ScriptLink link;
					link.FromNode = item.value("fromNode", std::uint32_t{ 0 });
					link.FromPin = item.value("fromPin", 0);
					link.ToNode = item.value("toNode", std::uint32_t{ 0 });
					link.ToPin = item.value("toPin", 0);
					if (link.FromNode != 0 && link.ToNode != 0)
						loaded.Links.push_back(link);
				}
			}
		}

		nlohmann::json GraphJson(const ScriptAsset& script)
		{
			nlohmann::json root;
			root["type"] = "RuneNodeGraph";
			root["version"] = 1;
			root["name"] = script.Name;
			nlohmann::json nodes = nlohmann::json::array();
			for (const ScriptNode& node : script.Nodes)
			{
				nlohmann::json item;
				item["id"] = node.Id;
				item["type"] = node.Type;
				item["title"] = node.Title;
				item["position"] = { node.Position.x, node.Position.y };
				item["inputs"] = StringArrayJson(node.Inputs);
				item["outputs"] = StringArrayJson(node.Outputs);
				item["text"] = node.Text;
				nodes.push_back(std::move(item));
			}
			root["nodes"] = std::move(nodes);
			nlohmann::json links = nlohmann::json::array();
			for (const ScriptLink& link : script.Links)
			{
				nlohmann::json item;
				item["fromNode"] = link.FromNode;
				item["fromPin"] = link.FromPin;
				item["toNode"] = link.ToNode;
				item["toPin"] = link.ToPin;
				links.push_back(std::move(item));
			}
			root["links"] = std::move(links);
			return root;
		}

		// ---- Node graph -> Lua source ---------------------------------------

		struct GraphVector
		{
			float X = 0.0f;
			float Y = 0.0f;
			float Z = 0.0f;
		};

		std::string TrimText(std::string value)
		{
			const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
			value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
			value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
			return value;
		}

		bool ParseFloatText(const std::string& text, float& value)
		{
			std::istringstream stream(text);
			float parsed = 0.0f;
			if (!(stream >> parsed))
				return false;
			value = parsed;
			return std::isfinite(value);
		}

		bool ParseVectorText(const std::string& text, GraphVector& out)
		{
			std::string normalized = text;
			for (char& c : normalized)
			{
				if (c == ',' || c == ';')
					c = ' ';
			}
			std::istringstream stream(normalized);
			GraphVector parsed;
			if (!(stream >> parsed.X >> parsed.Y >> parsed.Z))
				return false;
			out = parsed;
			return std::isfinite(out.X) && std::isfinite(out.Y) && std::isfinite(out.Z);
		}

		std::string NumberLiteral(float value)
		{
			if (!std::isfinite(value))
				value = 0.0f;
			std::ostringstream out;
			out << std::setprecision(9) << value;
			return out.str();
		}

		std::string VectorLiteral(const GraphVector& value)
		{
			return "{ x = " + NumberLiteral(value.X) + ", y = " + NumberLiteral(value.Y) +
				", z = " + NumberLiteral(value.Z) + " }";
		}

		std::string VectorLiteralFromText(const std::string& text)
		{
			GraphVector value;
			ParseVectorText(text, value);
			return VectorLiteral(value);
		}

		std::string LuaStringEscape(const std::string& text)
		{
			std::string out;
			out.reserve(text.size());
			for (const unsigned char c : text)
			{
				switch (c)
				{
				case '\\': out += "\\\\"; break;
				case '"': out += "\\\""; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				case '\t': out += "\\t"; break;
				default:
					if (c < 32 || c > 126)
					{
						char buffer[8];
						std::snprintf(buffer, sizeof(buffer), "\\%03u", static_cast<unsigned>(c));
						out += buffer;
					}
					else
					{
						out.push_back(static_cast<char>(c));
					}
					break;
				}
			}
			return out;
		}

		std::string SingleLineComment(const std::string& text)
		{
			std::string out;
			out.reserve(text.size());
			for (const char c : text)
				out.push_back(c == '\n' || c == '\r' ? ' ' : c);
			return out;
		}

		const ScriptNode* NodeFind(const ScriptAsset& script, std::uint32_t id)
		{
			for (const ScriptNode& node : script.Nodes)
			{
				if (node.Id == id)
					return &node;
			}
			return nullptr;
		}

		int PinIndexOf(const std::vector<std::string>& pins, const std::string& name)
		{
			for (int index = 0; index < static_cast<int>(pins.size()); ++index)
			{
				if (pins[static_cast<std::size_t>(index)] == name)
					return index;
			}
			return -1;
		}

		const ScriptLink* IncomingLink(const ScriptAsset& script, std::uint32_t nodeId, int inputPin)
		{
			if (inputPin < 0)
				return nullptr;
			for (const ScriptLink& link : script.Links)
			{
				if (link.ToNode == nodeId && static_cast<int>(link.ToPin) == inputPin)
					return &link;
			}
			return nullptr;
		}

		std::string VectorInputExpression(const ScriptAsset& script, const ScriptNode& node)
		{
			const int pin = PinIndexOf(node.Inputs, "Vector");
			if (const ScriptLink* link = IncomingLink(script, node.Id, pin))
			{
				if (const ScriptNode* from = NodeFind(script, link->FromNode))
				{
					if (from->Type == "Vector")
						return VectorLiteralFromText(from->Text);
				}
			}
			return VectorLiteralFromText(node.Text);
		}

		std::string ConditionInputExpression(const ScriptAsset& script, const ScriptNode& node)
		{
			const int pin = PinIndexOf(node.Inputs, "Condition");
			if (const ScriptLink* link = IncomingLink(script, node.Id, pin))
			{
				if (const ScriptNode* from = NodeFind(script, link->FromNode))
				{
					if (from->Type == "Number")
					{
						float value = 0.0f;
						ParseFloatText(from->Text, value);
						return "(" + NumberLiteral(value) + " ~= 0)";
					}
					if (from->Type == "Vector")
					{
						GraphVector value;
						ParseVectorText(from->Text, value);
						return "((" + NumberLiteral(value.X) + " ~= 0) or (" +
							NumberLiteral(value.Y) + " ~= 0) or (" +
							NumberLiteral(value.Z) + " ~= 0))";
					}
					if (from->Type == "On Update" && link->FromPin >= 0 &&
						static_cast<std::size_t>(link->FromPin) < from->Outputs.size() &&
						from->Outputs[static_cast<std::size_t>(link->FromPin)] == "Delta Time")
					{
						return "(dt ~= 0)";
					}
				}
			}

			const std::string text = TrimText(node.Text);
			std::string lower = text;
			std::transform(lower.begin(), lower.end(), lower.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (lower == "true")
				return "true";
			if (lower.empty() || lower == "false")
				return "false";
			float value = 0.0f;
			if (ParseFloatText(lower, value))
				return "(" + NumberLiteral(value) + " ~= 0)";
			return "false";
		}

		std::string IndentText(int level)
		{
			return std::string(static_cast<std::size_t>((std::max)(level, 0)), '\t');
		}

		void EmitFlowFromPin(const ScriptAsset& script, const ScriptNode& node, const std::string& outputName,
			bool inUpdate, std::vector<std::uint32_t>& stack, int indent, std::string& out);

		void EmitFlowNode(const ScriptAsset& script, std::uint32_t nodeId, bool inUpdate,
			std::vector<std::uint32_t>& stack, int indent, std::string& out)
		{
			const ScriptNode* node = NodeFind(script, nodeId);
			if (!node)
				return;
			if (std::find(stack.begin(), stack.end(), nodeId) != stack.end())
			{
				out += IndentText(indent) + "-- skipped cyclic link to node " + std::to_string(nodeId) + "\n";
				return;
			}

			stack.push_back(nodeId);
			if (node->Type == "Branch")
			{
				const std::string condition = ConditionInputExpression(script, *node);
				out += IndentText(indent) + "if " + condition + " then\n";
				EmitFlowFromPin(script, *node, "True", inUpdate, stack, indent + 1, out);
				out += IndentText(indent) + "else\n";
				EmitFlowFromPin(script, *node, "False", inUpdate, stack, indent + 1, out);
				out += IndentText(indent) + "end\n";
				stack.pop_back();
				return;
			}

			if (node->Type == "Log")
			{
				out += IndentText(indent) + "rune.log(\"" + LuaStringEscape(node->Text) + "\")\n";
			}
			else if (node->Type == "Translate" || node->Type == "Rotate")
			{
				const bool translate = node->Type == "Translate";
				const std::string vector = VectorInputExpression(script, *node);
				out += IndentText(indent) + "do\n";
				out += IndentText(indent + 1) + "local v = " + vector + "\n";
				out += IndentText(indent + 1) + "local p = rune." +
					(translate ? "getPosition" : "getRotation") + "(self.entity)\n";
				out += IndentText(indent + 1) + "rune." + (translate ? "setPosition" : "setRotation") +
					"(self.entity, p.x + v.x, p.y + v.y, p.z + v.z)\n";
				out += IndentText(indent) + "end\n";
			}
			else if (node->Type == "Set Position" || node->Type == "Set Rotation" || node->Type == "Set Scale")
			{
				const std::string vector = VectorInputExpression(script, *node);
				const char* setter = node->Type == "Set Position"
					? "setPosition"
					: (node->Type == "Set Rotation" ? "setRotation" : "setScale");
				out += IndentText(indent) + "do\n";
				out += IndentText(indent + 1) + "local v = " + vector + "\n";
				out += IndentText(indent + 1) + "rune." + setter + "(self.entity, v.x, v.y, v.z)\n";
				out += IndentText(indent) + "end\n";
			}
			else
			{
				// Value and event nodes are not statements in a flow chain.
				stack.pop_back();
				return;
			}

			EmitFlowFromPin(script, *node, "Flow", inUpdate, stack, indent, out);
			stack.pop_back();
		}

		void EmitFlowFromPin(const ScriptAsset& script, const ScriptNode& node, const std::string& outputName,
			bool inUpdate, std::vector<std::uint32_t>& stack, int indent, std::string& out)
		{
			const int pin = PinIndexOf(node.Outputs, outputName);
			if (pin < 0)
				return;
			for (const ScriptLink& link : script.Links)
			{
				if (link.FromNode == node.Id && static_cast<int>(link.FromPin) == pin)
					EmitFlowNode(script, link.ToNode, inUpdate, stack, indent, out);
			}
		}

		std::string EmitEventBody(const ScriptAsset& script, const std::string& eventType, bool inUpdate)
		{
			std::string body;
			for (const ScriptNode& node : script.Nodes)
			{
				if (node.Type != eventType)
					continue;
				std::vector<std::uint32_t> stack;
				stack.push_back(node.Id);
				EmitFlowFromPin(script, node, "Flow", inUpdate, stack, 1, body);
			}
			if (body.empty())
				body = "\t-- no connected flow nodes\n";
			return body;
		}

		bool ParseNodeGraphHeader(const std::string& content, const std::filesystem::path& path,
			ScriptAsset& loaded, bool& found, std::string& error)
		{
			found = false;
			std::istringstream in(content);
			std::string line;
			bool inHeader = false;
			bool complete = false;
			std::string jsonText;
			while (std::getline(in, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!inHeader)
				{
					if (line == NodeGraphBeginMarker)
						inHeader = true;
					continue;
				}
				if (line == NodeGraphEndMarker)
				{
					complete = true;
					break;
				}
				if (line.rfind("-- ", 0) == 0)
					line.erase(0, 3);
				else if (line.rfind("--", 0) == 0)
					line.erase(0, 2);
				if (!jsonText.empty())
					jsonText.push_back('\n');
				jsonText += line;
			}
			if (!inHeader)
				return true;
			found = true;
			if (!complete)
			{
				error = "Node graph header in '" + path.string() + "' is missing its end marker";
				return false;
			}

			nlohmann::json root;
			try
			{
				root = nlohmann::json::parse(jsonText);
			}
			catch (const std::exception& exception)
			{
				error = "Invalid node graph header in '" + path.string() + "': " + exception.what();
				return false;
			}
			if (!root.is_object() || root.value("type", std::string()) != "RuneNodeGraph" ||
				root.value("version", 1) != 1)
			{
				error = "Unsupported node graph header in '" + path.string() + "'";
				return false;
			}

			loaded.Kind = ScriptKind::NodeGraph;
			loaded.Name = root.value("name", path.stem().string());
			LoadGraphArrays(root, loaded);
			loaded.Source = ScriptNodeGraphSourceGenerate(loaded);
			loaded.SourcePath = path;
			loaded.Dirty = false;
			return true;
		}

		// Legacy pre-Lua node-graph files were JSON "RuneScript" documents.
		bool ParseLegacyScriptJson(const std::string& content, const std::filesystem::path& path,
			ScriptAsset& loaded, bool& found, std::string& error)
		{
			found = false;
			const std::string trimmed = TrimText(content);
			if (trimmed.empty() || trimmed.front() != '{')
				return true;
			nlohmann::json root;
			try
			{
				root = nlohmann::json::parse(content);
			}
			catch (const std::exception&)
			{
				return true;
			}
			if (!root.is_object() || root.value("type", std::string()) != "RuneScript")
				return true;
			if (root.value("version", 1) != 1)
			{
				error = "Unsupported legacy script version in '" + path.string() + "'";
				return false;
			}
			found = true;
			try
			{
				loaded.Name = root.value("name", path.stem().string());
				loaded.SourcePath = path;
				if (root.value("kind", std::string("text")) == "nodegraph")
				{
					loaded.Kind = ScriptKind::NodeGraph;
					LoadGraphArrays(root, loaded);
					loaded.Source = ScriptNodeGraphSourceGenerate(loaded);
				}
				else
				{
					loaded.Kind = ScriptKind::Lua;
					loaded.Source = root.value("source", std::string());
				}
				loaded.Dirty = false;
			}
			catch (const std::exception& exception)
			{
				error = "Invalid legacy script '" + path.string() + "': " + exception.what();
				found = false;
				return false;
			}
			return true;
		}
	}

	const char* ScriptKindName(ScriptKind kind)
	{
		switch (kind)
		{
		case ScriptKind::NodeGraph: return "NodeGraph";
		default: return "Lua";
		}
	}

	const std::vector<std::string>& ScriptNodeTypesGet()
	{
		static const std::vector<std::string> types = [] {
			std::vector<std::string> list;
			for (const NodeTemplate& nodeTemplate : NodeTemplatesGet())
				list.emplace_back(nodeTemplate.Type);
			return list;
		}();
		return types;
	}

	ScriptNode ScriptNodeCreate(std::uint32_t id, const std::string& type, const glm::vec2& position)
	{
		ScriptNode node;
		node.Id = id;
		node.Type = type;
		node.Title = type;
		node.Position = position;

		const std::vector<NodeTemplate>& templates = NodeTemplatesGet();
		const auto found = std::find_if(templates.begin(), templates.end(),
			[&](const NodeTemplate& nodeTemplate) { return type == nodeTemplate.Type; });
		if (found != templates.end())
		{
			node.Text = found->DefaultText;
			for (const char* input : found->Inputs)
				node.Inputs.emplace_back(input);
			for (const char* output : found->Outputs)
				node.Outputs.emplace_back(output);
		}
		else
		{
			node.Inputs.emplace_back("In");
			node.Outputs.emplace_back("Out");
		}
		return node;
	}

	std::string ScriptNodeGraphSourceGenerate(const ScriptAsset& script)
	{
		std::ostringstream out;
		out << "-- Generated by Rune Node Editor from node graph '" << SingleLineComment(script.Name) << "'.\n"
			<< "-- Edit the graph in the Node Editor, or edit this Lua directly as a Lua script.\n\n"
			<< "local Script = {}\n\n";

		const auto hasEvent = [&](const char* type) {
			return std::any_of(script.Nodes.begin(), script.Nodes.end(),
				[&](const ScriptNode& node) { return node.Type == type; });
		};
		const bool hasStart = hasEvent("On Start");
		const bool hasUpdate = hasEvent("On Update");
		const bool hasDestroy = hasEvent("On Destroy");

		if (hasStart)
		{
			out << "local function run_onStart(self)\n"
				<< EmitEventBody(script, "On Start", false)
				<< "end\n\n"
				<< "function Script:onStart()\n"
				<< "\trun_onStart(self)\n"
				<< "end\n\n";
		}
		if (hasUpdate)
		{
			out << "local function run_onUpdate(self, dt)\n"
				<< EmitEventBody(script, "On Update", true)
				<< "end\n\n"
				<< "function Script:onUpdate(dt)\n"
				<< "\trun_onUpdate(self, dt)\n"
				<< "end\n\n";
		}
		if (hasDestroy)
		{
			out << "local function run_onDestroy(self)\n"
				<< EmitEventBody(script, "On Destroy", false)
				<< "end\n\n"
				<< "function Script:onDestroy()\n"
				<< "\trun_onDestroy(self)\n"
				<< "end\n\n";
		}
		if (!hasStart && !hasUpdate && !hasDestroy)
			out << "-- Add an On Start, On Update or On Destroy node to run this graph.\n\n";
		out << "return Script\n";
		return out.str();
	}

	void ScriptNodeGraphSourceSync(ScriptAsset& script)
	{
		if (script.Kind == ScriptKind::NodeGraph)
			script.Source = ScriptNodeGraphSourceGenerate(script);
	}

	std::string ScriptStemGet(const std::string& name)
	{
		std::string stem;
		for (const char c : name)
		{
			const unsigned char uc = static_cast<unsigned char>(c);
			if (std::isalnum(uc) || c == '-' || c == '_')
				stem.push_back(c);
			else if (c == ' ' || c == '.')
				stem.push_back('_');
		}
		if (stem.empty())
			stem = "script";
		return stem;
	}

	std::string ScriptDefaultSourceGet(const std::string& name)
	{
		const std::string stem = ScriptStemGet(name);
		std::ostringstream out;
		out << "-- " << stem << ".lua\n"
			<< "-- Attached entities receive an instance table (self) with self.entity = EntityId.\n"
			<< "-- Lifecycle: onStart(self), onUpdate(self, dt), onDestroy(self).\n"
			<< "-- rune.* API: log, warn, error, getPosition/setPosition, getRotation/setRotation (Euler degrees),\n"
			<< "--             getScale/setScale, findEntity(name), getTime(), getDeltaTime().\n\n"
			<< "local Script = {}\n\n"
			<< "function Script:onStart()\n"
			<< "\trune.log(\"" << stem << " started on entity \" .. tostring(self.entity))\n"
			<< "end\n\n"
			<< "function Script:onUpdate(dt)\n"
			<< "\t-- local rotation = rune.getRotation(self.entity)\n"
			<< "\t-- rune.setRotation(self.entity, rotation.x, rotation.y + 90 * dt, rotation.z)\n"
			<< "end\n\n"
			<< "return Script\n";
		return out.str();
	}

	bool ScriptFileWrite(const std::filesystem::path& path, const ScriptAsset& script, std::string& error)
	{
		if (path.empty())
		{
			error = "Empty script path";
			return false;
		}
		std::error_code ec;
		if (path.has_parent_path())
		{
			std::filesystem::create_directories(path.parent_path(), ec);
			if (ec)
			{
				error = "Failed to create script directory: " + ec.message();
				return false;
			}
		}

		std::string content;
		if (script.Kind == ScriptKind::NodeGraph)
		{
			std::ostringstream out;
			out << NodeGraphBeginMarker << '\n';
			const std::string json = GraphJson(script).dump(2);
			std::istringstream lines(json);
			std::string line;
			while (std::getline(lines, line))
				out << "-- " << line << '\n';
			out << NodeGraphEndMarker << '\n';
			out << ScriptNodeGraphSourceGenerate(script);
			content = out.str();
		}
		else
		{
			content = script.Source;
		}

		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file)
		{
			error = "Failed to open script file for writing: " + path.string();
			return false;
		}
		file.write(content.data(), static_cast<std::streamsize>(content.size()));
		if (!file.good())
		{
			error = "Failed to write script file: " + path.string();
			return false;
		}
		return true;
	}

	bool ScriptFileRead(const std::filesystem::path& path, ScriptAsset& script, std::string& error)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file)
		{
			error = "Failed to open script file: " + path.string();
			return false;
		}
		std::ostringstream stream;
		stream << file.rdbuf();
		if (file.bad())
		{
			error = "Failed to read script file: " + path.string();
			return false;
		}
		const std::string content = stream.str();

		ScriptAsset loaded;
		loaded.Name = path.stem().string();
		loaded.SourcePath = path;

		bool found = false;
		if (!ParseNodeGraphHeader(content, path, loaded, found, error))
			return false;
		if (found)
		{
			script = std::move(loaded);
			return true;
		}

		found = false;
		if (!ParseLegacyScriptJson(content, path, loaded, found, error))
			return false;
		if (found)
		{
			script = std::move(loaded);
			return true;
		}

		loaded.Kind = ScriptKind::Lua;
		loaded.Source = content;
		loaded.Name = path.stem().string();
		loaded.SourcePath = path;
		loaded.Dirty = false;
		script = std::move(loaded);
		return true;
	}
}
