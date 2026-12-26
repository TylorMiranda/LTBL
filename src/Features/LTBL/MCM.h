#pragma once

/**
 * @brief Let There Be Light's SkyUI MCM, through MCM Helper.
 *
 * Every checkbox and slider bound to a feature's settings is listed in MCMCatalog.json (built from the
 * features' menu code by tools/ltbl-mcm/catalog.py, with its range and hover text). At startup the bridge
 * writes the MCM pages for the installed features and the current values, so the MCM and the Open Shaders
 * menu start from the same settings. When the MCM closes, changed values are applied to the features and saved.
 */
namespace LTBLMCM
{
	/** @brief Writes the MCM config, defaults and current values. Call once features have loaded. */
	void WriteFiles();

	/** @brief Starts listening for the MCM closing. Call at kDataLoaded. */
	void Register();

	/** @brief Reads the MCM's saved values and applies any that changed. */
	void ApplyChanges();
}
