#include "td/telegram/DiemDeviceLink.h"
#include "td/utils/tests.h"

TEST(DiemDeviceLink, RoundTrip) {
  const td::string token("\0\xff\xfe\x01", 4);
  const td::string parameter = "AAH-_w";
  auto link = td::get_diem_device_link(token, parameter);
  ASSERT_EQ("tg://login?token=AP_-AQ&blah=AAH-_w", link);
  auto parsed = td::parse_diem_device_link(td::Slice(link), true).move_as_ok();
  ASSERT_EQ(token, parsed.token);
  ASSERT_EQ(parameter, parsed.parameter);
  ASSERT_EQ("tg://login?token=AP_-AQ", td::get_diem_device_link(token, {}));
}

TEST(DiemDeviceLink, PlainConfirmationIgnoresOtherParameters) {
  for (auto link : {"tg://login?token=dG9rZW4", "tg://login?token=dG9rZW4&blah=invalid%&extra=x",
                    "TG://LOGIN?extra=x&TOKEN=dG9rZW4&blah=", "tg://login?token=dG9rZW4#fragment"}) {
    auto parsed = td::parse_diem_device_link(td::Slice(link), false).move_as_ok();
    ASSERT_EQ("token", parsed.token);
    ASSERT_TRUE(parsed.parameter.empty());
  }
  auto parsed = td::parse_diem_device_link("tg://login?blah=Y29kZQ&x=y&token=dG9rZW4", true).move_as_ok();
  ASSERT_EQ("token", parsed.token);
  ASSERT_EQ("Y29kZQ", parsed.parameter);
}

TEST(DiemDeviceLink, RejectsInvalidLinks) {
  for (auto link : {"https://login?token=dG9rZW4", "tg://login?blah=Y29kZQ", "tg://login?token=",
                    "tg://login?token=%", "tg://login?token=dG9rZW4&token=YWJj"}) {
    ASSERT_TRUE(td::parse_diem_device_link(td::Slice(link), false).is_error());
  }
  for (auto link : {"tg://login?token=dG9rZW4", "tg://login?token=dG9rZW4&blah=",
                    "tg://login?token=dG9rZW4&blah=YQ==", "tg://login?token=dG9rZW4&blah=a",
                    "tg://login?token=dG9rZW4&blah=YQ&blah=Yg"}) {
    ASSERT_TRUE(td::parse_diem_device_link(td::Slice(link), true).is_error());
  }
  ASSERT_TRUE(!td::is_diem_link_parameter("a&token=YQ"));
  ASSERT_TRUE(!td::is_diem_link_parameter(td::string(4097, 'A')));
}

TEST(DiemDeviceLink, ExactBoxedConfirmationAndProof) {
  auto accept = td::boxed_diem_query(td::telegram_api::auth_acceptLoginToken(td::BufferSlice("tok")));
  auto query = td::boxed_diem_query(td::DiemRawQuery(td::DiemRawQuery::INVOKE_WITH_DEVICE_LINK, accept, "resp"));
  ASSERT_EQ("a5bfe9f704726573700000004dad94e803746f6b", td::hex_encode(query));
  ASSERT_TRUE(td::is_diem_device_link_confirmation(query));
  auto proved = td::boxed_diem_query(td::DiemRawQuery(td::DiemRawQuery::INVOKE_WITH_IDENTITY_PROOF, query, "proof"));
  ASSERT_EQ("68c6b4610570726f6f660000a5bfe9f704726573700000004dad94e803746f6b", td::hex_encode(proved));
  ASSERT_TRUE(!td::is_diem_device_link_confirmation(accept));
  ASSERT_TRUE(!td::is_diem_device_link_confirmation(proved));
  ASSERT_TRUE(!td::is_diem_device_link_confirmation(query + "extra"));
  for (size_t size = 0; size < query.size(); size++) {
    ASSERT_TRUE(!td::is_diem_device_link_confirmation(td::Slice(query).substr(0, size)));
  }
}

TEST(DiemDeviceLink, ConfirmationBoundsAndMethod) {
  auto accept = td::boxed_diem_query(td::telegram_api::auth_acceptLoginToken(td::BufferSlice("tok")));
  for (size_t size : {size_t(0), size_t(1), size_t(65536), size_t(65537)}) {
    auto query = td::boxed_diem_query(td::DiemRawQuery(td::DiemRawQuery::INVOKE_WITH_DEVICE_LINK,
                                                     accept, td::string(size, 'r')));
    ASSERT_EQ(size > 0 && size <= 65536, td::is_diem_device_link_confirmation(query));
  }
  auto empty = td::boxed_diem_query(td::telegram_api::auth_acceptLoginToken(td::BufferSlice()));
  ASSERT_TRUE(!td::is_diem_device_link_confirmation(td::boxed_diem_query(
      td::DiemRawQuery(td::DiemRawQuery::INVOKE_WITH_DEVICE_LINK, empty, "resp"))));
  auto export_query = td::boxed_diem_query(td::telegram_api::auth_exportLoginToken(1, "hash", {}));
  ASSERT_TRUE(!td::is_diem_device_link_confirmation(td::boxed_diem_query(
      td::DiemRawQuery(td::DiemRawQuery::INVOKE_WITH_DEVICE_LINK, export_query, "resp"))));
}
