/*
 * @file queues.hpp
 * @brief Preallocated SPSC queues connecting Worker threads and Primary.
 */

#pragma once

#include "validator/components/lock_free/spsc.hpp"
#include "validator/core/config.hpp"
#include "validator/core/types.hpp"

namespace catena::validator {

/// @brief Owns all Worker SPSC rings and the Worker-to-Primary availability ring.
///
/// Each ring has exactly one producer and one consumer by construction; see
/// validator.md section 3.4 for the ownership table.
struct WorkerQueues {
	BoundedSPSCRing<TransactionDescriptor> transaction_ingress;
	BoundedSPSCRing<OutboundBatch> batch_outbound;
	BoundedSPSCRing<IncomingBatch> batch_inbound;
	BoundedSPSCRing<PersistenceCompletionEvent> persistence_completion;
	BoundedSPSCRing<DisseminationCompletionEvent> dissemination_completion;
	BoundedSPSCRing<AvailableBatch> available_batch_ingress;

	WorkerQueues(const WorkerConfig& worker, const PrimaryConfig& primary)
		: transaction_ingress(worker.ingress_queue_capacity)
		, batch_outbound(worker.outbound_queue_capacity)
		, batch_inbound(worker.inbound_queue_capacity)
		, persistence_completion(worker.persistence_completion_queue_capacity)
		, dissemination_completion(worker.dissemination_completion_queue_capacity)
		, available_batch_ingress(primary.available_batch_queue_capacity)
	{
	}
};

} // namespace catena::validator
