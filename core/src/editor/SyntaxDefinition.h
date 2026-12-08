#pragma once

#include <faifocode/syntax/SyntaxDefinition.h>

#include <cstddef>
#include <vector>

class QString;

namespace faifocode {

// The syntax tables live in ketplus-syntax, shared with the FaifoCode phone app; these take Qt
// strings.
inline constexpr std::size_t syntaxKeywordSetCount = ketplus::syntax::keywordSetCount;

using SyntaxDefinition = ketplus::syntax::SyntaxDefinition;
using SyntaxChoice = ketplus::syntax::SyntaxChoice;

[[nodiscard]] const SyntaxDefinition& syntaxDefinitionForPath(const QString& filePath);
[[nodiscard]] const SyntaxDefinition* syntaxDefinitionByName(const QString& name);
// Languages users can pick manually, sorted by display name.
[[nodiscard]] const std::vector<SyntaxChoice>& syntaxChoices();
[[nodiscard]] QString syntaxDisplayName(const QString& name);

} // namespace faifocode
