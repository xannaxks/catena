#include "validator/validator_node.hpp"

#include <utility>

namespace catena::validator {

ValidatorNode::ValidatorNode(
	const ValidatorConfig& config,
	std::unique_ptr<Database> database,
	std::unique_ptr<WorkerNode> worker,
	std::unique_ptr<PrimaryNode> primary,
	std::unique_ptr<ExecutionNode> execution)
	: config_(config)
	, database_(std::move(database))
	, worker_(std::move(worker))
	, primary_(std::move(primary))
	, execution_(std::move(execution))
{
}

ValidatorNode::~ValidatorNode()
{
	stop();
}

Result<std::unique_ptr<ValidatorNode>> ValidatorNode::create(
	const ValidatorConfig& config,
	const SigningKey& signing_key,
	std::map<ValidatorId, PublicKey> committee_keys,
	const std::string& database_path)
{
	if (!config.isValid())
	{
		return makeError(
			ErrorCode::invalid_argument,
			"invalid validator configuration");
	}
	auto database = Database::open(database_path);
	if (!database)
	{
		return std::unexpected(database.error());
	}
	auto worker = WorkerNode::create(config, **database);
	if (!worker)
	{
		return std::unexpected(worker.error());
	}
	auto primary = PrimaryNode::create(
		config,
		**database,
		(*worker)->queues().available_batch_ingress,
		signing_key,
		std::move(committee_keys));
	if (!primary)
	{
		return std::unexpected(primary.error());
	}
	auto execution = ExecutionNode::create(
		config,
		**database,
		(*primary)->queues().ordered_batch_output,
		(*primary)->queues().execution_completion);
	if (!execution)
	{
		return std::unexpected(execution.error());
	}
	std::unique_ptr<ValidatorNode> node(new ValidatorNode(
		config,
		std::move(*database),
		std::move(*worker),
		std::move(*primary),
		std::move(*execution)));
	return node;
}

Status ValidatorNode::recover()
{
	if (running_ || stopped_)
	{
		return Status::error(
			ErrorCode::invalid_state,
			"cannot recover a running or stopped validator");
	}
	const Status execution_status = execution_->recover();
	if (!execution_status)
	{
		return execution_status;
	}
	const Status primary_status = primary_->recover();
	if (!primary_status)
	{
		return primary_status;
	}
	recovered_ = true;
	return Status::success();
}

Status ValidatorNode::start()
{
	if (running_ || stopped_)
	{
		return Status::error(
			ErrorCode::invalid_state,
			"validator node cannot start in its current state");
	}
	if (!recovered_)
	{
		const Status recovered = recover();
		if (!recovered)
		{
			return recovered;
		}
	}
	const Status execution_status = execution_->start();
	if (!execution_status)
	{
		return execution_status;
	}
	const Status primary_status = primary_->start();
	if (!primary_status)
	{
		execution_->stop();
		return primary_status;
	}
	const Status worker_status = worker_->start();
	if (!worker_status)
	{
		primary_->stop();
		execution_->stop();
		return worker_status;
	}
	running_ = true;
	return Status::success();
}

void ValidatorNode::stop()
{
	if (stopped_)
	{
		return;
	}
	stopped_ = true;
	running_ = false;
	if (worker_)
	{
		worker_->stop();
	}
	if (primary_)
	{
		primary_->stop();
	}
	if (execution_)
	{
		execution_->stop();
	}
	if (database_)
	{
		(void)database_->close();
	}
}

} // namespace catena::validator
