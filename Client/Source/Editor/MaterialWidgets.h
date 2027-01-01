#pragma once

namespace Rune
{
	struct MaterialAsset;
	class AssetRegistry;
}

namespace EditorUi
{
	// Shared editable material fields used by the main editor Inspector and the
	// Asset Editor Materials panel. Writes changed=true when working is edited.
	void MaterialEditorFields(Rune::MaterialAsset& working, const Rune::AssetRegistry& assets, bool& changed);
}
