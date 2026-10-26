// Blah application adapter. Device keys, semantic audits and approval stay in
// the application. Keeping opaque transport here avoids touching upstream RPCs.
#include "td/telegram/Requests.h"
#include "td/telegram/ChatManager.h"
#include "td/telegram/AccountManager.h"
#include "td/telegram/AuthManager.h"
#include "td/telegram/DiemDeviceLink.h"
#include "td/telegram/DialogId.h"
#include "td/telegram/DiemRawQuery.h"
#include "td/telegram/Global.h"
#include "td/telegram/net/NetQueryCreator.h"
#include "td/telegram/StickersManager.h"
#include "td/telegram/Td.h"
#include "td/telegram/UserManager.h"
#include "td/telegram/misc.h"

namespace td {
namespace {

class GetDiemDeviceLinkQuery final : public Td::ResultHandler {
  Promise<td_api::object_ptr<td_api::diemDeviceLinkRequest>> promise_;
  string parameter_;

 public:
  explicit GetDiemDeviceLinkQuery(Promise<td_api::object_ptr<td_api::diemDeviceLinkRequest>> &&promise)
      : promise_(std::move(promise)) {}

  void send(DiemDeviceLink link) {
    parameter_ = std::move(link.parameter);
    send_query(G()->net_query_creator().create(telegram_api::blah_getDeviceLink(BufferSlice(link.token))));
  }

  void on_result(BufferSlice packet) final {
    auto result = fetch_result<telegram_api::blah_getDeviceLink>(packet);
    if (result.is_error()) {
      return on_error(result.move_as_error());
    }
    auto link = result.move_as_ok();
    if (link->request_.empty() || link->request_.size() > 4096) {
      return on_error(Status::Error(500, "Invalid Diem device-link request"));
    }
    promise_.set_value(td_api::make_object<td_api::diemDeviceLinkRequest>(
        link->request_.as_slice().str(), std::move(parameter_)));
  }

  void on_error(Status status) final { promise_.set_error(std::move(status)); }
};

template <class Query>
class GetDiemProfileQuery final : public Td::ResultHandler {
  Promise<td_api::object_ptr<td_api::diemResourceProfile>> promise_;
  int64 resource_id_ = 0;

 public:
  explicit GetDiemProfileQuery(Promise<td_api::object_ptr<td_api::diemResourceProfile>> &&promise)
      : promise_(std::move(promise)) {}

  template <class Input>
  void send(int64 resource_id, telegram_api::object_ptr<Input> input) {
    resource_id_ = resource_id;
    vector<telegram_api::object_ptr<Input>> inputs;
    inputs.push_back(std::move(input));
    send_query(G()->net_query_creator().create(Query(std::move(inputs))));
  }

  void on_result(BufferSlice packet) final {
    auto result = fetch_result<Query>(packet);
    if (result.is_error()) {
      return on_error(result.move_as_error());
    }
    auto profiles = result.move_as_ok();
    if (profiles.empty()) {
      return promise_.set_value(td_api::make_object<td_api::diemResourceProfile>(string()));
    }
    if (profiles.size() != 1 || profiles[0]->id_ != resource_id_ || profiles[0]->profile_.empty()) {
      return on_error(Status::Error(500, "Invalid Diem profile response"));
    }
    promise_.set_value(td_api::make_object<td_api::diemResourceProfile>(profiles[0]->profile_.as_slice().str()));
  }

  void on_error(Status status) final { promise_.set_error(std::move(status)); }
};

class InvokeDiemIdentityQuery final : public Td::ResultHandler {
  Promise<td_api::object_ptr<td_api::diemQueryResult>> promise_;

 public:
  explicit InvokeDiemIdentityQuery(Promise<td_api::object_ptr<td_api::diemQueryResult>> &&promise)
      : promise_(std::move(promise)) {}

  void send(const td_api::invokeDiemIdentityQuery &request) {
    if (request.query_.size() < 4 || request.query_.size() > 131072 ||
        request.proof_.empty() || request.proof_.size() > 262144) {
      return on_error(Status::Error(400, "Invalid Diem identity query"));
    }
    send_query(G()->net_query_creator().create(DiemRawQuery(
        DiemRawQuery::INVOKE_WITH_IDENTITY_PROOF, request.query_, request.proof_)));
  }

  void on_result(BufferSlice packet) final {
    promise_.set_value(td_api::make_object<td_api::diemQueryResult>(packet.as_slice().str()));
  }
  void on_error(Status status) final { promise_.set_error(std::move(status)); }
};

}  // namespace

void Requests::on_request(uint64 id, const td_api::getUserDiemProfile &request) {
  auto promise = create_request_promise<td_api::object_ptr<td_api::diemResourceProfile>>(id);
  auto input_user = td_->user_manager_->get_input_user(UserId(request.user_id_));
  if (input_user.is_error()) {
    return promise.set_error(input_user.move_as_error());
  }
  td_->create_handler<GetDiemProfileQuery<telegram_api::blah_getUserProfile>>(std::move(promise))
      ->send(request.user_id_, input_user.move_as_ok());
}

void Requests::on_request(uint64 id, const td_api::getChatDiemProfile &request) {
  auto promise = create_request_promise<td_api::object_ptr<td_api::diemResourceProfile>>(id);
  DialogId dialog_id(request.chat_id_);
  if (dialog_id.get_type() != DialogType::Channel) {
    return promise.set_error(400, "Chat must be a supergroup or channel");
  }
  auto input_channel = td_->chat_manager_->get_input_channel(dialog_id.get_channel_id());
  if (input_channel == nullptr) {
    return promise.set_error(400, "Supergroup or channel not found");
  }
  td_->create_handler<GetDiemProfileQuery<telegram_api::blah_getChannelProfile>>(std::move(promise))
      ->send(dialog_id.get_channel_id().get(), std::move(input_channel));
}

void Requests::on_request(uint64 id, const td_api::getStickerSetDiemProfile &request) {
  auto promise = create_request_promise<td_api::object_ptr<td_api::diemResourceProfile>>(id);
  auto input_set = td_->stickers_manager_->get_input_sticker_set(StickerSetId(request.set_id_));
  if (input_set == nullptr) {
    return promise.set_error(400, "Sticker set not found");
  }
  td_->create_handler<GetDiemProfileQuery<telegram_api::blah_getStickerSetProfile>>(std::move(promise))
      ->send(request.set_id_, std::move(input_set));
}

void Requests::on_request(uint64 id, td_api::invokeDiemIdentityQuery &request) {
  td_->create_handler<InvokeDiemIdentityQuery>(
      create_request_promise<td_api::object_ptr<td_api::diemQueryResult>>(id))->send(request);
}

void Requests::on_request(uint64 id, td_api::setDiemDeviceLinkRequest &request) {
  if (!clean_input_string(request.link_parameter_)) {
    return send_error_raw(id, 400, "Strings must be encoded in UTF-8");
  }
  send_closure(td_->auth_manager_actor_, &AuthManager::set_diem_device_link_request, id,
               std::move(request.request_), std::move(request.link_parameter_));
}

void Requests::on_request(uint64 id, td_api::prepareDiemQrCodeAuthentication &request) {
  if (!clean_input_string(request.domain_)) {
    return send_error_raw(id, 400, "Strings must be encoded in UTF-8");
  }
  send_closure(td_->auth_manager_actor_, &AuthManager::prepare_diem_qr_code_authentication, id,
               std::move(request.domain_));
}

void Requests::on_request(uint64 id, td_api::getDiemDeviceLinkRequest &request) {
  if (td_->auth_manager_->is_bot()) {
    return send_error_raw(id, 400, "The method is not available to bots");
  }
  if (!clean_input_string(request.link_)) {
    return send_error_raw(id, 400, "Strings must be encoded in UTF-8");
  }
  auto promise = create_request_promise<td_api::object_ptr<td_api::diemDeviceLinkRequest>>(id);
  auto link = parse_diem_device_link(request.link_, true);
  if (link.is_error()) {
    return promise.set_error(link.move_as_error());
  }
  td_->create_handler<GetDiemDeviceLinkQuery>(std::move(promise))->send(link.move_as_ok());
}

void Requests::on_request(uint64 id, td_api::prepareDiemDeviceLinkConfirmation &request) {
  if (td_->auth_manager_->is_bot()) {
    return send_error_raw(id, 400, "The method is not available to bots");
  }
  if (!clean_input_string(request.domain_)) {
    return send_error_raw(id, 400, "Strings must be encoded in UTF-8");
  }
  if (!clean_input_string(request.link_)) {
    return send_error_raw(id, 400, "Strings must be encoded in UTF-8");
  }
  auto link = parse_diem_device_link(request.link_, true);
  if (link.is_error()) {
    return td_->send_error(id, link.move_as_error());
  }
  if (request.response_.empty() || request.response_.size() > 65536) {
    return td_->send_error(id, Status::Error(400, "Invalid Diem device-link response"));
  }
  auto accept = boxed_diem_query(telegram_api::auth_acceptLoginToken(BufferSlice(link.ok().token)));
  auto query = boxed_diem_query(DiemRawQuery(DiemRawQuery::INVOKE_WITH_DEVICE_LINK,
                                           std::move(accept), std::move(request.response_)));
  send_closure(td_->auth_manager_actor_, &AuthManager::prepare_diem_invocation, id,
               std::move(request.domain_), std::move(query));
}

void Requests::on_request(uint64 id, td_api::confirmDiemDeviceLink &request) {
  if (td_->auth_manager_->is_bot()) {
    return send_error_raw(id, 400, "The method is not available to bots");
  }
  send_closure(td_->account_manager_actor_, &AccountManager::confirm_diem_device_link,
               std::move(request.query_), std::move(request.proof_),
               create_request_promise<td_api::object_ptr<td_api::session>>(id));
}

}  // namespace td
