import os
import tempfile

from base_test import BaseShellTest


class TestVtshVariant(BaseShellTest):
    # 1. Пустая строка и EOF
    def test_empty_and_eof(self):
        self.execute("", "")
        self.execute("   \n\t\n   ", "")

    # 2 и 3. Вызов по абсолютному пути: без аргументов и с несколькими аргументами
    def test_absolute_path_and_args(self):
        self.execute("/bin/true", "")
        self.execute("/bin/echo hello world from vtsh", "hello world from vtsh")

    # 4. Лишние пробелы в начале, середине и конце
    def test_extra_spaces(self):
        self.execute("   /bin/echo     one    two   three   ", "one two three")

    # 5. Передача специально заданной переменной окружения
    def test_environment_variable(self):
        custom_env = os.environ.copy()
        custom_env["VTSH_TEST_VAR"] = "secret_value_42"
        status, stdout, _ = self.shell.execute("/usr/bin/printenv VTSH_TEST_VAR", env=custom_env)
        self.assertEqual(status, 0)
        self.assertEqual(stdout, "secret_value_42")

    # 6. Несуществующая и неисполняемая команда
    def test_nonexistent_and_not_executable(self):
        # Несуществующий файл -> статус 127, shell не падает и выполняет следующую команду
        _, stderr = self.execute(
            "/bin/definitely_no_such_binary_123\n/bin/echo alive",
            expected="alive",
            expected_status=0,
        )
        self.assertIn("No such file or directory", stderr)

        # Код возврата 127 при выходе сразу после ошибки
        self.execute("/bin/definitely_no_such_binary_123", expected="", expected_status=127)

        # Неисполняемый файл -> статус 126
        with tempfile.NamedTemporaryFile(delete=False) as tmp:
            tmp_path = tmp.name
        self.add_test_file(tmp_path)
        os.chmod(tmp_path, 0o644)  # Права только на чтение/запись, без +x
        self.execute(tmp_path, expected="", expected_status=126)

    # 7. Ошибочный синтаксис не завершает shell
    def test_syntax_errors_do_not_crash_shell(self):
        bad_inputs = [
            "; /bin/echo hi",
            "&& /bin/echo hi",
            "|| /bin/echo hi",
            "/bin/echo hi ;",
            "/bin/echo hi &&",
            "/bin/echo hi ||",
            "/bin/echo hi && || /bin/echo bye",
        ]
        for bad in bad_inputs:
            _, stderr = self.execute(f"{bad}\n/bin/echo still_running", expected="still_running")
            self.assertIn("syntax error", stderr)

    # 8. Коды завершения 0 и не 0
    def test_exit_codes(self):
        self.execute("/bin/true", "", expected_status=0)
        self.execute("/bin/false", "", expected_status=1)

    # 9. Каждая ветвь логических операторов (;, &&, ||)
    def test_logical_operators_branches(self):
        # ; выполняется всегда
        self.execute("/bin/true ; /bin/echo after_true", "after_true")
        self.execute("/bin/false ; /bin/echo after_false", "after_false")

        # && выполняется только после успеха
        self.execute("/bin/true && /bin/echo and_ok", "and_ok")
        self.execute("/bin/false && /bin/echo and_skip", "", expected_status=1)

        # || выполняется только после ошибки
        self.execute("/bin/true || /bin/echo or_skip", "")
        self.execute("/bin/false || /bin/echo or_ok", "or_ok")

    # 10. Цепочка из трёх и более команд (проверка ленивости)
    def test_chains_of_three_or_more(self):
        self.execute(
            "/bin/true && /bin/echo recovered && /bin/false",
            "recovered",
            expected_status=1,
        )
        self.execute(
            "/bin/false ; /bin/echo no ; /bin/echo yes",
            "no\nyes",
        )
        self.execute(
            "/bin/false || /bin/false || /bin/echo recovered",
            "recovered",
        )
        # Ленивость: пропущенная команда после && не затирает код ошибки от false
        self.execute(
            "/bin/false && /bin/echo skipped || /bin/echo fallback",
            "fallback",
        )

    # 14. После выполнения cd новые команды выполняются в указанной директории
    def test_cd_changes_working_directory(self):
        self.execute("cd /tmp\n/bin/pwd", "/tmp")

    # Проверка встроенной команды exit
    def test_exit_builtin(self):
        self.execute("/bin/echo before\nexit\n/bin/echo after", "before")
