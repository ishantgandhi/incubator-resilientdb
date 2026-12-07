/*
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#include "executor/contract/executor/contract_executor.h"

#include <glog/logging.h>
#include <gtest/gtest.h>

#include <fstream>

#include "chain/storage/memory_db.h"

namespace resdb {
namespace contract {
namespace {

using resdb::storage::MemoryDB;
using ::testing::Test;

const std::string test_dir = std::string(getenv("TEST_SRCDIR")) + "/" +
                             std::string(getenv("TEST_WORKSPACE")) +
                             "/executor/contract/executor/";

std::string ToString(const Request& request) {
  std::string ret;
  request.SerializeToString(&ret);
  return ret;
}

class ContractTransactionManagerTest : public Test {
 public:
  ContractTransactionManagerTest() : executor_(&db_) {
    std::string contract_path = test_dir + "test_data/contract.json";
    contract_name_ = "token.sol:Token";

    std::ifstream contract_fstream(contract_path);
    if (!contract_fstream) {
      throw std::runtime_error(fmt::format(
          "Unable to open contract definition file {}", contract_path));
    }

    nlohmann::json definition = nlohmann::json::parse(contract_fstream);
    contracts_json_ = definition["contracts"];
  }

  Account CreateAccount() {
    Request request;
    Response response;

    request.set_cmd(Request::CREATE_ACCOUNT);
    std::unique_ptr<std::string> ret = executor_.ExecuteData(ToString(request));
    EXPECT_TRUE(ret != nullptr);
    response.ParseFromString(*ret);
    return response.account();
  }

  absl::StatusOr<Contract> Deploy(const Account& account,
                                  DeployInfo deploy_info) {
    Request request;
    Response response;

    request.set_caller_address(account.address());
    *request.mutable_deploy_info() = deploy_info;
    request.set_cmd(Request::DEPLOY);

    std::unique_ptr<std::string> ret = executor_.ExecuteData(ToString(request));
    EXPECT_TRUE(ret != nullptr);

    response.ParseFromString(*ret);
    if (response.ret() == 0) {
      return response.contract();
    } else {
      return absl::InternalError("DeployFail.");
    }
  }

  absl::StatusOr<uint256_t> Execute(const std::string& caller_address,
                                    const std::string& contract_address,
                                    const Params& params) {
    Request request;
    Response response;

    request.set_caller_address(caller_address);
    request.set_contract_address(contract_address);
    request.set_cmd(Request::EXECUTE);
    *request.mutable_func_params() = params;

    std::unique_ptr<std::string> ret = executor_.ExecuteData(ToString(request));
    EXPECT_TRUE(ret != nullptr);

    response.ParseFromString(*ret);

    if (response.ret() == 0) {
      return eevm::to_uint256(response.res());
    } else {
      return absl::InternalError("DeployFail.");
    }
  }

  absl::StatusOr<uint256_t> GetBalance(const std::string& account_address) {
    Request request;
    Response response;

    request.set_account(account_address);
    request.set_cmd(Request::GETBALANCE);

    std::unique_ptr<std::string> ret = executor_.ExecuteData(ToString(request));
    EXPECT_TRUE(ret != nullptr);

    response.ParseFromString(*ret);

    if (response.ret() == 0) {
      if (response.res().empty()) {
        return uint256_t(0);
      }
      return eevm::to_uint256(response.res());
    } else {
      return absl::InternalError("DeployFail.");
    }
  }

  absl::StatusOr<std::string> SetBalance(const std::string& account_address,
                                         const std::string& balance) {
    Request request;
    Response response;

    request.set_account(account_address);
    request.set_balance(balance);
    request.set_cmd(Request::SETBALANCE);

    std::unique_ptr<std::string> ret = executor_.ExecuteData(ToString(request));
    EXPECT_TRUE(ret != nullptr);

    response.ParseFromString(*ret);

    if (response.ret() == 0) {
      return response.res();
    } else {
      return absl::InternalError("DeployFail.");
    }
  }

  absl::StatusOr<std::string> TransferRoK(const std::string& from_address,
                                          const std::string& to_address,
                                          const std::string& amount_hex) {
    Request request;
    Response response;

    request.set_from_account(from_address);
    request.set_to_account(to_address);
    request.set_amount(amount_hex);
    request.set_cmd(Request::TRANSFER_ROK);

    std::unique_ptr<std::string> ret = executor_.ExecuteData(ToString(request));
    EXPECT_TRUE(ret != nullptr);

    response.ParseFromString(*ret);
    if (response.ret() == 0) {
      return response.res();
    }
    return absl::InternalError("TransferRoK fail.");
  }

 protected:
  std::string contract_name_;
  nlohmann::json contracts_json_;
  MemoryDB db_;
  ContractTransactionManager executor_;
};

TEST_F(ContractTransactionManagerTest, ExecContract) {
  // create an account.
  Account account = CreateAccount();
  EXPECT_FALSE(account.address().empty());

  std::string contract_name = contract_name_;
  std::string contract_code = contracts_json_[contract_name]["bin"];
  nlohmann::json func_hashes = contracts_json_[contract_name]["hashes"];

  // deploy
  DeployInfo deploy_info;
  deploy_info.set_contract_bin(contract_code);
  deploy_info.set_contract_name(contract_name);

  for (auto& func : func_hashes.items()) {
    FuncInfo* new_func = deploy_info.add_func_info();
    new_func->set_func_name(func.key());
    new_func->set_hash(func.value());
  }
  deploy_info.add_init_param("1000");

  absl::StatusOr<Contract> contract_or = Deploy(account, deploy_info);
  EXPECT_TRUE(contract_or.ok());
  Contract contract = *contract_or;

  // query owner should return 1000
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 0x3e8);
  }

  Account transfer_receiver = CreateAccount();
  EXPECT_FALSE(account.address().empty());
  // receiver 0
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(transfer_receiver.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 0);
  }

  // transfer 400 to receiver
  {
    Params func_params;
    func_params.set_func_name("transfer(address,uint256)");
    func_params.add_param(transfer_receiver.address());
    func_params.add_param("400");

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 1);
  }

  // query owner should return 600
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 600);
  }

  // receiver 400
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(transfer_receiver.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 400);
  }
}

TEST_F(ContractTransactionManagerTest, DeployFail) {
  // create an account.
  Account account = CreateAccount();
  EXPECT_FALSE(account.address().empty());

  std::string contract_name = contract_name_;
  std::string contract_code = contracts_json_[contract_name]["bin"];
  nlohmann::json func_hashes = contracts_json_[contract_name]["hashes"];

  // deploy
  DeployInfo deploy_info;
  deploy_info.set_contract_bin(contract_code);
  deploy_info.set_contract_name(contract_name);

  for (auto& func : func_hashes.items()) {
    FuncInfo* new_func = deploy_info.add_func_info();
    new_func->set_func_name(func.key());
    new_func->set_hash(func.value());
  }
  // deploy_info.add_init_param("1000");

  absl::StatusOr<Contract> contract_or = Deploy(account, deploy_info);
  EXPECT_FALSE(contract_or.ok());
}

TEST_F(ContractTransactionManagerTest, NoFunc) {
  // create an account.
  Account account = CreateAccount();
  EXPECT_FALSE(account.address().empty());

  std::string contract_name = contract_name_;
  std::string contract_code = contracts_json_[contract_name]["bin"];
  nlohmann::json func_hashes = contracts_json_[contract_name]["hashes"];

  // deploy
  DeployInfo deploy_info;
  deploy_info.set_contract_bin(contract_code);
  deploy_info.set_contract_name(contract_name);

  for (auto& func : func_hashes.items()) {
    FuncInfo* new_func = deploy_info.add_func_info();
    new_func->set_func_name(func.key());
    new_func->set_hash(func.value());
  }
  deploy_info.add_init_param("1000");

  absl::StatusOr<Contract> contract_or = Deploy(account, deploy_info);
  EXPECT_TRUE(contract_or.ok());
  Contract contract = *contract_or;

  {
    Params func_params;
    func_params.set_func_name("balanceOf()");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_FALSE(result.ok());
  }
}

TEST_F(ContractTransactionManagerTest, GetFromKV) {
  // create an account.
  Account account = CreateAccount();
  EXPECT_FALSE(account.address().empty());

  std::string contract_name = contract_name_;
  std::string contract_code = contracts_json_[contract_name]["bin"];
  nlohmann::json func_hashes = contracts_json_[contract_name]["hashes"];

  // deploy
  DeployInfo deploy_info;
  deploy_info.set_contract_bin(contract_code);
  deploy_info.set_contract_name(contract_name);

  for (auto& func : func_hashes.items()) {
    FuncInfo* new_func = deploy_info.add_func_info();
    new_func->set_func_name(func.key());
    new_func->set_hash(func.value());
  }
  deploy_info.add_init_param("1000");

  absl::StatusOr<Contract> contract_or = Deploy(account, deploy_info);
  EXPECT_TRUE(contract_or.ok());
  Contract contract = *contract_or;

  // query owner should return 1000
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 0x3e8);
  }

  Account transfer_receiver = CreateAccount();
  EXPECT_FALSE(account.address().empty());
  // receiver 0
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(transfer_receiver.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 0);
  }

  // transfer 400 to receiver
  {
    Params func_params;
    func_params.set_func_name("transfer(address,uint256)");
    func_params.add_param(transfer_receiver.address());
    func_params.add_param("400");

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 1);
  }

  // query owner should return 600
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 600);

    {
      auto result = GetBalance(account.address());
      EXPECT_EQ(*result, 600);
    }
  }

  // receiver 400
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(transfer_receiver.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 400);

    {
      auto result = GetBalance(transfer_receiver.address());
      EXPECT_EQ(*result, 400);
    }
  }

  {
    {
      auto result = SetBalance(account.address(), "1000");
      EXPECT_EQ(*result, "1");
    }
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 1000);

    {
      auto result = GetBalance(account.address());
      EXPECT_EQ(*result, 1000);
    }
  }
}

TEST_F(ContractTransactionManagerTest, TransferRoKHappyPath) {
  Account from = CreateAccount();
  Account to = CreateAccount();
  EXPECT_FALSE(from.address().empty());
  EXPECT_FALSE(to.address().empty());

  EXPECT_TRUE(SetBalance(from.address(), "0x3e8").ok());  // 1000
  EXPECT_TRUE(SetBalance(to.address(), "0x0").ok());

  auto bal_from = GetBalance(from.address());
  ASSERT_TRUE(bal_from.ok());
  EXPECT_EQ(*bal_from, 1000);

  auto xfer = TransferRoK(from.address(), to.address(), "0x190");  // 400
  EXPECT_TRUE(xfer.ok());
  EXPECT_EQ(*xfer, "1");

  bal_from = GetBalance(from.address());
  auto bal_to = GetBalance(to.address());
  ASSERT_TRUE(bal_from.ok());
  ASSERT_TRUE(bal_to.ok());
  EXPECT_EQ(*bal_from, 600);
  EXPECT_EQ(*bal_to, 400);
}

TEST_F(ContractTransactionManagerTest, TransferRoKInsufficientFunds) {
  Account from = CreateAccount();
  Account to = CreateAccount();
  EXPECT_TRUE(SetBalance(from.address(), "0x64").ok());  // 100

  auto xfer = TransferRoK(from.address(), to.address(), "0x65");  // 101
  EXPECT_FALSE(xfer.ok());

  auto bal_from = GetBalance(from.address());
  ASSERT_TRUE(bal_from.ok());
  EXPECT_EQ(*bal_from, 100);
}

TEST_F(ContractTransactionManagerTest, TransferRoKZeroAmount) {
  Account from = CreateAccount();
  Account to = CreateAccount();
  EXPECT_TRUE(SetBalance(from.address(), "0x64").ok());

  auto xfer = TransferRoK(from.address(), to.address(), "0x0");
  EXPECT_FALSE(xfer.ok());
}

TEST_F(ContractTransactionManagerTest, TransferRoKMissingAccount) {
  Account from = CreateAccount();
  EXPECT_TRUE(SetBalance(from.address(), "0x64").ok());

  auto xfer = TransferRoK(from.address(),
                          "0x1be8e78d765a2e63339fc99a66320db73158a35a", "0x1");
  EXPECT_FALSE(xfer.ok());
}

TEST_F(ContractTransactionManagerTest, AccountPersistenceAcrossRestart) {
  Account from = CreateAccount();
  Account to = CreateAccount();
  EXPECT_TRUE(SetBalance(from.address(), "0x2a").ok());  // 42

  // New manager on the same MemoryDB simulates process restart / reload.
  ContractTransactionManager restarted(&db_);

  Request get_req;
  Response get_resp;
  get_req.set_account(from.address());
  get_req.set_cmd(Request::GETBALANCE);
  std::unique_ptr<std::string> get_ret =
      restarted.ExecuteData(ToString(get_req));
  ASSERT_TRUE(get_ret != nullptr);
  get_resp.ParseFromString(*get_ret);
  EXPECT_EQ(get_resp.ret(), 0);
  EXPECT_EQ(eevm::to_uint256(get_resp.res()), 42);

  // Transfer succeeds only if both accounts were reloaded from persistence.
  Request xfer_req;
  Response xfer_resp;
  xfer_req.set_from_account(from.address());
  xfer_req.set_to_account(to.address());
  xfer_req.set_amount("0x1");
  xfer_req.set_cmd(Request::TRANSFER_ROK);
  std::unique_ptr<std::string> xfer_ret =
      restarted.ExecuteData(ToString(xfer_req));
  ASSERT_TRUE(xfer_ret != nullptr);
  xfer_resp.ParseFromString(*xfer_ret);
  EXPECT_EQ(xfer_resp.ret(), 0);
}

TEST_F(ContractTransactionManagerTest, GetFromKV2) {
  // create an account.
  Account account = CreateAccount();
  EXPECT_FALSE(account.address().empty());

  std::string contract_name = contract_name_;
  std::string contract_code = contracts_json_[contract_name]["bin"];
  nlohmann::json func_hashes = contracts_json_[contract_name]["hashes"];

  // deploy
  DeployInfo deploy_info;
  deploy_info.set_contract_bin(contract_code);
  deploy_info.set_contract_name(contract_name);

  for (auto& func : func_hashes.items()) {
    FuncInfo* new_func = deploy_info.add_func_info();
    new_func->set_func_name(func.key());
    new_func->set_hash(func.value());
  }
  deploy_info.add_init_param("1000");

  absl::StatusOr<Contract> contract_or = Deploy(account, deploy_info);
  EXPECT_TRUE(contract_or.ok());
  Contract contract = *contract_or;

  // query owner should return 1000
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 0x3e8);
  }

  // Account transfer_receiver = CreateAccount();
  // EXPECT_FALSE(account.address().empty());
  // receiver 0
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param("0x1be8e78d765a2e63339fc99a66320db73158a35a");

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 0);
  }

  // transfer 400 to receiver
  {
    Params func_params;
    func_params.set_func_name("transfer(address,uint256)");
    func_params.add_param("0x1be8e78d765a2e63339fc99a66320db73158a35a");
    func_params.add_param("400");

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 1);
  }

  // query owner should return 600
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param(account.address());

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 600);

    {
      auto result = GetBalance(account.address());
      EXPECT_EQ(*result, 600);
    }
  }

  // receiver 400
  {
    Params func_params;
    func_params.set_func_name("balanceOf(address)");
    func_params.add_param("0x1be8e78d765a2e63339fc99a66320db73158a35a");

    auto result =
        Execute(account.address(), contract.contract_address(), func_params);
    EXPECT_EQ(*result, 400);

    {
      auto result = GetBalance("0x1be8e78d765a2e63339fc99a66320db73158a35a");
      EXPECT_EQ(*result, 400);
    }
  }
}

}  // namespace
}  // namespace contract
}  // namespace resdb
