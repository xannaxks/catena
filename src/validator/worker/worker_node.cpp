#include "validator/worker/worker_node.hpp"

#include <utility>

namespace catena::validator {

WorkerNode::WorkerNode(
	const ValidatorConfig& config,
	std::unique_ptr<Database> database)
	: config_(config)
	, owned_database_(std::move(database))
	, database_(owned_database_.get())
	, batch_store_(*database_, config_.worker.persistence_policy == PersistencePolicy::durable_sync)
	, transaction_pool_(
		  config_.worker.transaction_buffer_size,
		  config_.worker.transaction_buffer_pool_capacity)
	, batch_pool_(
		  config_.worker.batch_buffer_size,
		  config_.worker.batch_buffer_pool_capacity)
	, queues_(config_.worker, config_.primary)
	, accept_(
		  config_.worker,
		  config_.network,
		  queues_.transaction_ingress,
		  transaction_pool_,
		  stats_)
	, main_(
		  config_.worker,
		  config_.network,
		  queues_,
		  transaction_pool_,
		  batch_pool_,
		  batch_store_,
		  stats_)
	, propagate_(
		  config_.worker,
		  config_.network,
		  queues_,
		  batch_pool_,
		  stats_)
{
}

WorkerNode::WorkerNode(
	const ValidatorConfig& config,
	Database& database)
	: config_(config)
	, owned_database_(nullptr)
	, database_(&database)
	, batch_store_(*database_, config_.worker.persistence_policy == PersistencePolicy::durable_sync)
	, transaction_pool_(
		  config_.worker.transaction_buffer_size,
		  config_.worker.transaction_buffer_pool_capacity)
	, batch_pool_(
		  config_.worker.batch_buffer_size,
		  config_.worker.batch_buffer_pool_capacity)
	, queues_(config_.worker, config_.primary)
	, accept_(
		  config_.worker,
		  config_.network,
		  queues_.transaction_ingress,
		  transaction_pool_,
		  stats_)
	, main_(
		  config_.worker,
		  config_.network,
		  queues_,
		  transaction_pool_,
		  batch_pool_,
		  batch_store_,
		  stats_)
	, propagate_(
		  config_.worker,
		  config_.network,
		  queues_,
		  batch_pool_,
		  stats_)
{
}

WorkerNode::~WorkerNode()
{
	stop();
}

Result<std::unique_ptr<WorkerNode>> WorkerNode::create(
	const ValidatorConfig& config,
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
	std::unique_ptr<WorkerNode> node(new WorkerNode(config, std::move(*database)));
	return node;
}

Result<std::unique_ptr<WorkerNode>> WorkerNode::create(
	const ValidatorConfig& config,
	Database& database)
{
	if (!config.isValid())
	{
		return makeError(
			ErrorCode::invalid_argument,
			"invalid validator configuration");
	}
	std::unique_ptr<WorkerNode> node(new WorkerNode(config, database));
	return node;
}

Status WorkerNode::start()
{
	if (running_)
	{
		return Status::error(ErrorCode::invalid_state, "worker node already running");
	}
	const auto propagate_status = propagate_.start();
	if (!propagate_status.ok())
	{
		return propagate_status;
	}
	const auto main_status = main_.start();
	if (!main_status.ok())
	{
		propagate_.stop();
		return main_status;
	}
	const auto accept_status = accept_.start();
	if (!accept_status.ok())
	{
		main_.stop();
		propagate_.stop();
		return accept_status;
	}
	running_ = true;
	return Status::success();
}

void WorkerNode::stop()
{
	if (!running_)
	{
		accept_.stop();
		main_.stop();
		propagate_.stop();
		return;
	}
	running_ = false;
	accept_.stop();
	propagate_.stop();
	main_.stop();
	if (owned_database_ != nullptr)
	{
		(void)owned_database_->close();
	}
}

} // namespace catena::validator
