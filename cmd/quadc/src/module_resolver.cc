#include "module_resolver.h"
#include <quadrate/qc/module_resolver.h>
#include <unordered_map>

// Global module version pins (set from command-line -l flags)
static std::unordered_map<std::string, std::string> g_moduleVersionPins;

// Global module include paths (set from command-line -I flags)
static std::vector<std::string> g_moduleIncludePaths;

void setModuleVersionPins(const std::unordered_map<std::string, std::string>& pins) {
	g_moduleVersionPins = pins;
}

void setModuleIncludePaths(const std::vector<std::string>& paths) {
	g_moduleIncludePaths = paths;
}

ResolvedModule findModuleFiles(const std::string& moduleName, const std::string& sourceDir) {
	Qd::ModuleSearch search;
	search.sourceDir = sourceDir;
	search.includePaths = g_moduleIncludePaths;
	search.versionPins = g_moduleVersionPins;
	ResolvedModule resolved;
	if (isQdFile(moduleName)) {
		const std::string file = Qd::findModuleFile(moduleName, search);
		if (!file.empty()) {
			resolved.files = {file};
		}
		resolved.namespaceName = Qd::getPackageFromModuleName(moduleName);
		return resolved;
	}
	const Qd::ModuleLocation location = Qd::findModule(moduleName, search);
	if (!location.directory.empty()) {
		resolved.files = Qd::moduleFiles(location.directory);
	}
	resolved.ambiguous = location.ambiguous;
	resolved.namespaceName = location.namespaceName.empty() ? moduleName : location.namespaceName;
	return resolved;
}
