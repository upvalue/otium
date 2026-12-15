#include "helpers.h"
#include "internal.h"

TEST(bytevector_script) {
  ot_state* rt = new_core_runtime();
  ot_gc_stress(rt, true);
  eval_file(rt, "tests/library/bytevectors.ot");
  ot_destroy(rt);
}

TEST(bytevectors_and_utf8) {
  ot_state* rt = new_core_runtime();
  ot_gc_stress(rt, true);
  const char* checks[] = {
      "(= (bytevector-length #u8(1 2)) 2)",
      "(let ((b #u8(1))) (and (not (eq? b (copy b))) (= (get (copy b) 0) 1)))",
      "(let ((b #u8(1))) (put! b 0 2 0 3) (= (get b 0) 3))",
      "(let ((b #u8(1))) (try (put! b 0 2 3 4) (catch e nil)) (= (get b 0) 2))",
      "(let ((b #u8(1))) (try (put! b 0 2 0) (catch e nil)) (= (get b 0) 1))",
      "(try (utf8->string #u8(255)) (catch e (and (condition-of-type? e 'decode-error) "
      "(condition-of-type? e 'io-error) (condition-of-type? e 'error))))",
      "(let ((b #u8(65 226 130 172))) (try (utf8->string b 1 3) (catch e (= (get e :position) "
      "1))))",
      "(let ((b #u8(65 226 130 172))) (try (utf8->string b 2) (catch e (= (get e :position) 2))))",
      "(equal? (utf8->string #u8(0 127 194 128 223 191 224 160 128 237 159 191 238 128 128 239 191 "
      "191 240 144 128 128 244 143 191 191)) (list->string (map integer->char '(0 127 128 2047 "
      "2048 55295 57344 65535 65536 1114111))))",
      "(let ((s (list->string (map integer->char '(0 127 128 2047 2048 55295 57344 65535 65536 "
      "1114111))))) (equal? s (utf8->string (string->utf8 s))))",
      "(begin (def saved-bytes (make-bytevector 4096 255)) (def saved-table (table saved-bytes "
      ":found)) (= (length (bytevector-append saved-bytes saved-bytes saved-bytes)) 12288))",
      "(and (eq? (get saved-table saved-bytes) :found) (= (bytevector-u8-ref saved-bytes 4095) "
      "255))"};
  for (size_t i = 0; i < sizeof(checks) / sizeof(*checks); i++) check_true(rt, checks[i]);
  ot_destroy(rt);
}

/* oti_utf8_valid, which checks foreign text and dev server requests. */
TEST(utf8_validation) {
  static const struct {
    const char* bytes;
    size_t size;
    bool valid;
  } cases[] = {
      {"", 0, true},
      {"hello", 5, true},
      {"a\0b", 3, true},
      {"\xc2\x80", 2, true},
      {"\xdf\xbf", 2, true},
      {"\xe0\xa0\x80", 3, true},
      {"\xed\x9f\xbf", 3, true},
      {"\xee\x80\x80", 3, true},
      {"\xef\xbf\xbf", 3, true},
      {"\xf0\x90\x80\x80", 4, true},
      {"\xf4\x8f\xbf\xbf", 4, true},
      {"\x80", 1, false},
      {"\xc0\xaf", 2, false},
      {"\xc1\xbf", 2, false},
      {"\xe0\x9f\xbf", 3, false},
      {"\xed\xa0\x80", 3, false},
      {"\xed\xbf\xbf", 3, false},
      {"\xf0\x8f\xbf\xbf", 4, false},
      {"\xf4\x90\x80\x80", 4, false},
      {"\xf5\x80\x80\x80", 4, false},
      {"\xff", 1, false},
      {"\xc2x", 2, false},
      {"\xc2\x80", 1, false},
      {"\xe2\x82\xac", 2, false},
      {"\xf0\x9f\x98\x80", 3, false},
      {"\xc2\0", 2, false},
  };

  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
    CHECK(oti_utf8_valid((const unsigned char*)cases[i].bytes, cases[i].size) == cases[i].valid);
}

static const test_case tests[] = {
    TEST_ENTRY(bytevector_script),
    TEST_ENTRY(bytevectors_and_utf8),
    TEST_ENTRY(utf8_validation),
};

TEST_SUITE(bytevectors, tests);
