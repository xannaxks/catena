#include "validator/primary/bullshark.hpp"

#include <utility>

namespace catena::validator {

BullsharkOrderer::BullsharkOrderer(std::size_t committee_size, std::size_t max_faults)
	: committee_size_(committee_size)
	, max_faults_(max_faults)
	, quorum_(2 * max_faults + 1)
{
}

ValidatorId BullsharkOrderer::leaderForRound(std::uint64_t round) const noexcept
{
	if (committee_size_ == 0)
	{
		return kInvalidValidatorId;
	}
	return static_cast<ValidatorId>((round / 2) % committee_size_);
}

bool BullsharkOrderer::isCommitted(const Hash& hash) const
{
	return committed_certificates_.contains(hash);
}

std::vector<BullsharkCommit> BullsharkOrderer::advance(const Dag& dag)
{
	std::vector<BullsharkCommit> commits;
	while (true)
	{
		const std::uint64_t round = next_decision_round_;
		const ValidatorId leader = leaderForRound(round);
		Hash leader_hash{};
		bool has_leader = false;
		for (const auto& hash : dag.certificatesInRound(round))
		{
			const auto* certificate = dag.get(hash);
			if (certificate != nullptr && certificate->header.author == leader)
			{
				leader_hash = hash;
				has_leader = true;
				break;
			}
		}

		const bool next_next_round_quorum = dag.roundCount(round + 2) >= quorum_;
		if (!has_leader)
		{
			if (next_next_round_quorum)
			{
				next_decision_round_ += 2;
				continue;
			}
			break;
		}

		const std::size_t support = dag.supportCount(leader_hash, round + 1);
		if (support >= quorum_)
		{
			const auto closure = dag.causalClosure(leader_hash);
			BullsharkCommit commit{};
			commit.round = round;
			commit.leader = leader;
			commit.leader_certificate = leader_hash;
			for (const auto& hash : closure)
			{
				if (committed_certificates_.insert(hash).second)
				{
					commit.ordered_certificates.push_back(hash);
				}
			}
			commits.push_back(std::move(commit));
			next_decision_round_ += 2;
			continue;
		}

		if (next_next_round_quorum)
		{
			next_decision_round_ += 2;
			continue;
		}
		break;
	}
	return commits;
}

void BullsharkOrderer::markRecovered(const Dag& dag)
{
	for (const auto* certificate : dag.allCertificates())
	{
		committed_certificates_.insert(certificate->hash);
	}
	const std::uint64_t max_round = dag.maxRound();
	next_decision_round_ = ((max_round / 2) + 1) * 2;
}

} // namespace catena::validator
