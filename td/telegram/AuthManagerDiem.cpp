// Blah's device-authentication transport adapter. Cryptography and private key
// custody stay in the application; these methods never receive a private key.
#include "td/telegram/AuthManager.h"
#include "td/telegram/DiemDeviceLink.h"
#include "td/telegram/Global.h"
#include "td/telegram/net/NetQueryCreator.h"
#include "td/telegram/Td.h"
#include "td/utils/Time.h"

namespace td {

void AuthManager::clear_diem_device_link() {
  diem_device_link_request_.clear();
  diem_link_parameter_.clear();
  diem_device_link_response_.clear();
  diem_pending_query_.clear();
  diem_pending_signup_ = false;
  diem_pending_qr_ = false;
}

void AuthManager::set_diem_device_link_request(uint64 query_id, string request, string parameter) {
  if (request.empty()) {
    if (!parameter.empty()) {
      return on_query_error(query_id, Status::Error(400, "Invalid Diem link parameter"));
    }
    if (!diem_device_link_request_.empty()) {
      on_new_query(query_id);
      clear_auth_state();
      update_state(State::WaitPhoneNumber);
      return on_current_query_ok();
    }
    return send_ok(query_id);
  }
  if (state_ != State::WaitPhoneNumber || net_query_id_ != 0 || !diem_pending_query_.empty() ||
      request.size() > 4096 || !is_diem_link_parameter(parameter)) {
    return on_query_error(query_id, Status::Error(400, "Invalid Diem device-link request"));
  }
  diem_device_link_request_ = std::move(request);
  diem_link_parameter_ = std::move(parameter);
  send_ok(query_id);
}

void AuthManager::prepare_diem_qr_code_authentication(uint64 query_id, string domain) {
  if (state_ != State::WaitDiemDeviceLink || domain.empty() || domain.size() > 253 ||
      net_query_id_ != 0 || !diem_pending_query_.empty()) {
    return on_query_error(query_id, Status::Error(400, "Diem QR authentication is not ready"));
  }
  // The final proof covers the export itself, not a new device-link registration.
  diem_pending_query_ = boxed_diem_query(telegram_api::auth_exportLoginToken(
      api_id_, api_hash_, UserId::get_input_user_ids(other_user_ids_)));
  diem_pending_signup_ = false;
  diem_pending_qr_ = true;
  on_new_query(query_id);
  start_net_query(NetQueryType::DiemIdentityChallenge,
                  G()->net_query_creator().create_unauth(telegram_api::blah_requestIdentityChallenge(domain)));
}

void AuthManager::on_diem_device_link(NetQueryPtr query) {
  auto result = fetch_result<telegram_api::blah_getDeviceLink>(std::move(query));
  if (result.is_error()) {
    auto error = result.move_as_error();
    if (error.message() == "LOGIN_TOKEN_EXPIRED" || error.message() == "LOGIN_TOKEN_INVALID") {
      send_export_login_token_query(true);
    } else {
      // A failed lookup must not race an approval by replacing the token.
      poll_export_login_code_timeout_.set_timeout_in(3.0);
    }
    return;
  }
  auto link = result.move_as_ok();
  if (link->request_.as_slice() != diem_device_link_request_ || link->response_.size() > 65536 ||
      ((link->flags_ & 1) != 0 && link->response_.empty())) {
    clear_auth_state();
    update_state(State::WaitPhoneNumber);
    return;
  }
  if ((link->flags_ & 1) != 0) {
    diem_device_link_response_ = link->response_.as_slice().str();
    poll_export_login_code_timeout_.cancel_timeout();
    update_state(State::WaitDiemDeviceLink);
  } else if (Time::now() >= login_token_expires_at_) {
    send_export_login_token_query(true);
  } else {
    set_login_token_expires_at(login_token_expires_at_);
  }
}

void AuthManager::get_diem_layer_config(uint64 query_id) {
  if (state_ != State::WaitPhoneNumber) {
    return on_query_error(query_id, Status::Error(400, "Diem login requires an unauthorized session"));
  }
  on_new_query(query_id);
  start_net_query(NetQueryType::DiemLayerConfig, G()->net_query_creator().create_unauth(
      DiemRawQuery(DiemRawQuery::INVOKE_WITH_LAYER, boxed_diem_query(telegram_api::blah_getConfig()))));
}

void AuthManager::prepare_diem_authentication(uint64 query_id, string domain, string contact, bool sign_up,
                                               string first_name, string last_name) {
  if (domain.empty() || domain.size() > 253 || !diem_pending_query_.empty()) {
    return on_query_error(query_id, Status::Error(400, "Invalid Diem authentication request"));
  }
  if (sign_up) {
    if ((state_ != State::WaitCode && state_ != State::WaitRegistration) ||
        send_code_helper_.get_phone_code_hash().empty() || first_name.empty()) {
      return on_query_error(query_id, Status::Error(400, "Diem signup is not ready"));
    }
    diem_pending_query_ = boxed_diem_query(telegram_api::auth_signUp(
        0, false, send_code_helper_.get_phone_number(), send_code_helper_.get_phone_code_hash(),
        first_name, last_name));
  } else {
    if (state_ != State::WaitPhoneNumber) {
      return on_query_error(query_id, Status::Error(400, "Diem code request is not ready"));
    }
    diem_pending_query_ = boxed_diem_query(send_code_helper_.send_code(
        contact.empty() ? domain : contact, SendCodeHelper::Settings(), api_id_, api_hash_));
  }
  diem_pending_signup_ = sign_up;
  diem_pending_qr_ = false;
  on_new_query(query_id);
  start_net_query(NetQueryType::DiemIdentityChallenge,
                  G()->net_query_creator().create_unauth(telegram_api::blah_requestIdentityChallenge(domain)));
}

void AuthManager::submit_diem_authentication(uint64 query_id, string proof) {
  if (net_query_id_ != 0 || diem_pending_query_.empty() || proof.empty() || proof.size() > 262144) {
    return on_query_error(query_id, Status::Error(400, "Invalid Diem identity proof"));
  }
  auto query = std::move(diem_pending_query_);
  diem_pending_query_.clear();
  auto sign_up = diem_pending_signup_;
  auto qr = diem_pending_qr_;
  diem_pending_signup_ = false;
  diem_pending_qr_ = false;
  on_new_query(query_id);
  start_net_query(qr ? NetQueryType::RequestQrCode : sign_up ? NetQueryType::SignUp : NetQueryType::SendCode,
                  G()->net_query_creator().create_unauth(DiemRawQuery(
                      DiemRawQuery::INVOKE_WITH_IDENTITY_PROOF, std::move(query), std::move(proof))));
}

void AuthManager::prepare_diem_invocation(uint64 query_id, string domain, string query) {
  if (state_ != State::Ok || domain.empty() || domain.size() > 253 || query.size() < 4 ||
      query.size() > 131072 || !diem_pending_query_.empty()) {
    return on_query_error(query_id, Status::Error(400, "Invalid Diem invocation request"));
  }
  diem_pending_query_ = std::move(query);
  diem_pending_signup_ = false;
  on_new_query(query_id);
  start_net_query(NetQueryType::DiemIdentityChallenge,
                  G()->net_query_creator().create(telegram_api::blah_requestIdentityChallenge(domain)));
}

void AuthManager::on_diem_layer_config(NetQueryPtr query) {
  auto result = fetch_result<telegram_api::blah_getConfig>(std::move(query));
  if (result.is_error()) { return on_current_query_error(result.move_as_error()); }
  auto value = result.move_as_ok();
  auto id = query_id_;
  query_id_ = 0;
  send_closure(G()->td(), &Td::send_result, id, td_api::make_object<td_api::diemLayerConfig>(
      value->discovery_domain_, value->dc_identity_.as_slice().str(), value->layer_));
}

void AuthManager::on_diem_identity_challenge(NetQueryPtr query) {
  auto auth_key_id = static_cast<int64>(query->response_auth_key_id());
  auto session_id = static_cast<int64>(query->response_session_id());
  auto result = fetch_result<telegram_api::blah_requestIdentityChallenge>(std::move(query));
  if (result.is_error()) {
    diem_pending_query_.clear();
    return on_current_query_error(result.move_as_error());
  }
  if (auth_key_id == 0 || session_id == 0) {
    diem_pending_query_.clear();
    return on_current_query_error(Status::Error(500, "Missing local MTProto channel binding"));
  }
  auto value = result.move_as_ok();
  auto id = query_id_;
  query_id_ = 0;
  send_closure(G()->td(), &Td::send_result, id, td_api::make_object<td_api::diemIdentityChallenge>(
      value->data_.as_slice().str(), diem_pending_query_, auth_key_id, session_id));
  if (state_ == State::Ok) {
    diem_pending_query_.clear();
  }
}

}  // namespace td
