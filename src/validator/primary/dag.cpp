#include "validator/primary/dag.hpp"

#include <algorithm>
#include <set>
#include <unordered_set>

namespace catena::validator {

DagInsertResult Dag::insert(const Certificate& certificate)
{
	const auto& header = certificate.header;
	if (certificates_.contains(certificate.hash))
	{
		return DagInsertResult::duplicate;
	}

	const auto round_it = by_round_.find(header.round);
	if (round_it != by_round_.end())
	{
		const auto author_it = round_it->second.find(header.author);
		if (author_it != round_it->second.end() && !(author_it->second == certificate.hash))
		{
			return DagInsertResult::conflicting_certificate;
		}
	}

	std::set<ValidatorId> parent_authors;
	for (const auto& parent_hash : header.parents)
	{
		const auto parent_it = certificates_.find(parent_hash);
		if (parent_it == certificates_.end())
		{
			return DagInsertResult::missing_dependency;
		}
		if (parent_it->second.header.round + 1 != header.round)
		{
			return DagInsertResult::invalid_parent_round;
		}
		if (!parent_authors.insert(parent_it->second.header.author).second)
		{
			return DagInsertResult::duplicate_parent_author;
		}
	}

	by_round_[header.round][header.author] = certificate.hash;
	certificates_.emplace(certificate.hash, certificate);
	return DagInsertResult::added;
}

bool Dag::contains(const Hash& hash) const
{
	return certificates_.contains(hash);
}

const Certificate* Dag::get(const Hash& hash) const
{
	const auto it = certificates_.find(hash);
	return it == certificates_.end() ? nullptr : &it->second;
}

std::vector<Hash> Dag::certificatesInRound(std::uint64_t round) const
{
	std::vector<Hash> hashes;
	const auto round_it = by_round_.find(round);
	if (round_it == by_round_.end())
	{
		return hashes;
	}
	hashes.reserve(round_it->second.size());
	for (const auto& [author, hash] : round_it->second)
	{
		hashes.push_back(hash);
	}
	return hashes;
}

std::size_t Dag::roundCount(std::uint64_t round) const
{
	const auto round_it = by_round_.find(round);
	return round_it == by_round_.end() ? 0U : round_it->second.size();
}

std::size_t Dag::supportCount(const Hash& parent_hash, std::uint64_t round) const
{
	const auto round_it = by_round_.find(round);
	if (round_it == by_round_.end())
	{
		return 0U;
	}
	std::size_t support = 0;
	for (const auto& [author, hash] : round_it->second)
	{
		(void)author;
		const auto* certificate = get(hash);
		if (certificate == nullptr)
		{
			continue;
		}
		if (std::find(
				certificate->header.parents.begin(),
				certificate->header.parents.end(),
				parent_hash)
			!= certificate->header.parents.end())
		{
			++support;
		}
	}
	return support;
}

std::vector<Hash> Dag::causalClosure(const Hash& root) const
{
	std::vector<const Certificate*> visited;
	std::unordered_set<Hash, HashHash> seen;
	std::vector<Hash> stack{root};
	while (!stack.empty())
	{
		const Hash current = stack.back();
		stack.pop_back();
		if (!seen.insert(current).second)
		{
			continue;
		}
		const auto* certificate = get(current);
		if (certificate == nullptr)
		{
			continue;
		}
		visited.push_back(certificate);
		for (const auto& parent : certificate->header.parents)
		{
			stack.push_back(parent);
		}
	}
	std::sort(
		visited.begin(),
		visited.end(),
		[](const Certificate* lhs, const Certificate* rhs) {
			if (lhs->header.round != rhs->header.round)
			{
				return lhs->header.round < rhs->header.round;
			}
			return lhs->header.author < rhs->header.author;
		});
	std::vector<Hash> ordered;
	ordered.reserve(visited.size());
	for (const auto* certificate : visited)
	{
		ordered.push_back(certificate->hash);
	}
	return ordered;
}

std::uint64_t Dag::maxRound() const noexcept
{
	return by_round_.empty() ? 0U : by_round_.rbegin()->first;
}

std::size_t Dag::trimBeforeRound(std::uint64_t min_round)
{
	std::size_t removed = 0;
	auto it = by_round_.begin();
	while (it != by_round_.end() && it->first < min_round)
	{
		for (const auto& [author, hash] : it->second)
		{
			(void)author;
			removed += certificates_.erase(hash);
		}
		it = by_round_.erase(it);
	}
	return removed;
}

std::vector<const Certificate*> Dag::allCertificates() const
{
	std::vector<const Certificate*> result;
	result.reserve(certificates_.size());
	for (const auto& [hash, certificate] : certificates_)
	{
		(void)hash;
		result.push_back(&certificate);
	}
	std::sort(
		result.begin(),
		result.end(),
		[](const Certificate* lhs, const Certificate* rhs) {
			if (lhs->header.round != rhs->header.round)
			{
				return lhs->header.round < rhs->header.round;
			}
			return lhs->header.author < rhs->header.author;
		});
	return result;
}

} // namespace catena::validator
