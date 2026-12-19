#include "validator/worker/dissemination_tracker.hpp"

namespace catena::validator {

DisseminationTracker::DisseminationTracker(std::size_t ack_threshold)
	: ack_threshold_(ack_threshold)
{
}

bool DisseminationTracker::add(
	const OutboundBatch& batch,
	std::uint64_t now_ms,
	bool& completion_due)
{
	completion_due = false;
	auto [it, inserted] = entries_.try_emplace(batch.batch.hash);
	if (!inserted)
	{
		return false;
	}
	it->second.batch = batch;
	it->second.last_sent_ms = now_ms;
	if (ack_threshold_ == 0)
	{
		it->second.completion_emitted = true;
		completion_due = true;
	}
	return true;
}

AckOutcome DisseminationTracker::recordAck(
	const Hash& hash,
	ValidatorId peer,
	bool success,
	std::uint32_t& acknowledged_peers)
{
	auto it = entries_.find(hash);
	if (it == entries_.end())
	{
		return AckOutcome::unknown_batch;
	}
	auto& entry = it->second;
	acknowledged_peers = static_cast<std::uint32_t>(entry.acked_by.size());
	if (!success)
	{
		return AckOutcome::failure;
	}
	const auto [_, inserted] = entry.acked_by.insert(peer);
	acknowledged_peers = static_cast<std::uint32_t>(entry.acked_by.size());
	if (!inserted)
	{
		return AckOutcome::duplicate;
	}
	if (!entry.completion_emitted && entry.acked_by.size() >= ack_threshold_)
	{
		entry.completion_emitted = true;
		return AckOutcome::threshold_reached;
	}
	return AckOutcome::counted;
}

bool DisseminationTracker::contains(const Hash& hash) const
{
	return entries_.find(hash) != entries_.end();
}

bool DisseminationTracker::isAcked(const Hash& hash, ValidatorId peer) const
{
	auto it = entries_.find(hash);
	if (it == entries_.end())
	{
		return false;
	}
	return it->second.acked_by.find(peer) != it->second.acked_by.end();
}

const DisseminationTracker::Entry* DisseminationTracker::find(const Hash& hash) const
{
	auto it = entries_.find(hash);
	if (it == entries_.end())
	{
		return nullptr;
	}
	return &it->second;
}

std::vector<const DisseminationTracker::Entry*> DisseminationTracker::collectRetryCandidates(
	std::uint64_t now_ms,
	std::uint64_t retry_interval_ms) const
{
	std::vector<const Entry*> candidates;
	for (const auto& [hash, entry] : entries_)
	{
		if (entry.completion_emitted)
		{
			continue;
		}
		if (now_ms >= entry.last_sent_ms && now_ms - entry.last_sent_ms >= retry_interval_ms)
		{
			candidates.push_back(&entry);
		}
	}
	return candidates;
}

std::uint32_t DisseminationTracker::markRetried(const Hash& hash, std::uint64_t now_ms)
{
	auto it = entries_.find(hash);
	if (it == entries_.end())
	{
		return 0;
	}
	++it->second.retries;
	it->second.last_sent_ms = now_ms;
	return it->second.retries;
}

void DisseminationTracker::remove(const Hash& hash)
{
	entries_.erase(hash);
}

} // namespace catena::validator
