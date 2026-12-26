#pragma once

/**
 * @file network_module.h
 * @brief message::node 统一入口 — 一行 include 引入所有功能
 */

#include "message_base.h"
#include "transport.h"
#include "intra_process_transport.h"
#include "queue_transport.h"
#include "publisher.h"
#include "subscriber.h"
#include "service_server.h"
#include "service_client.h"
#include "node_handle.h"

#include <debug/debug_config.hpp>

#ifdef DSWY_NODE_ENABLED
#include "http_transport.h"
#include "node_master.h"
#endif
