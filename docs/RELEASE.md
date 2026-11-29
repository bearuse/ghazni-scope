# 새 버전 내기 (릴리스)

버전 태그를 올리면 GitHub Actions(`.github/workflows/release.yml`)가 나머지를 합니다.

## 1. 순서

1. `ghazni_scope/__init__.py`의 `__version__`을 새 번호로 바꿉니다(예: `0.13.0`).
2. `CHANGELOG.md` 맨 위에 `## 0.13.0` 절을 쓰고, 무엇이 바뀌었는지 적습니다. **이 절이 없으면 릴리스가 거부됩니다**(`tools/release_notes.py`가 이 절을 릴리스 설명으로 씀).
3. 매뉴얼을 고쳤다면 `make manual-pdf`로 PDF를 다시 만듭니다.
4. 이것을 `main`에 머지한 뒤, 그 커밋에 태그를 붙여 올립니다.

```sh
git checkout main && git pull
git tag v0.13.0
git push origin v0.13.0
```

**git 없이 (폰이나 웹 브라우저로)**: 4번에서 태그 대신, GitHub 저장소 → **Actions** → 왼쪽 **release** → 오른쪽 **Run workflow** → Branch는 `main` 그대로 → **Run workflow**. 버전은 `ghazni_scope/__init__.py`의 것을 씁니다. 태그 `v0.13.0`은 릴리스를 만들 때 그 커밋에 저절로 생깁니다. 이미 있는 버전이면(태그가 있으면) 아무것도 하지 않고 멈춥니다. `main`이 아닌 브랜치에서 돌리면 거부됩니다.

> GitHub 웹의 **Releases → Draft a new release**로 직접 만들지는 마세요. 릴리스가 먼저 생겨서, 같은 릴리스를 만들려는 자동 작업이 "이미 있음"으로 실패합니다.

## 2. 자동으로 일어나는 일

| 단계 | 하는 일 |
|---|---|
| 확인 | 태그(`v0.13.0`)와 패키지의 버전(`0.13.0`)이 같은지, `CHANGELOG.md`에 그 절이 있는지. 다르면 여기서 멈춤 |
| 빌드 | 설치 파일(wheel)과 소스 묶음(sdist) |
| 시험 | 만든 wheel을 새 가상 환경에 설치하고 단위 시험(`tests/test_host.py`) |
| GitHub Release | 이름 `Ghazni Scope 0.13.0`, 설명 = 변경 이력의 그 절, 첨부 = wheel, sdist, 매뉴얼 PDF 두 개(한국어, 영어) |
| PyPI (선택) | 아래 3절을 해 두었을 때만 |

릴리스가 생기면 사용자는 이렇게 설치할 수 있습니다.

```sh
pipx install https://github.com/bearuse/ghazni-scope/releases/download/v0.13.0/ghazni_scope-0.13.0-py3-none-any.whl
```

## 3. PyPI에도 올리기 (선택, 한 번만 설정)

PyPI에 올리면 `pipx install ghazni-scope`만으로 설치됩니다. 토큰을 저장하지 않는 **신뢰할 수 있는 게시자(trusted publisher)** 방식을 씁니다.

1. <https://pypi.org>에 계정을 만들고 로그인합니다.
2. 계정 메뉴 → **Publishing** → **Add a new pending publisher**에 다음을 넣습니다.
   - PyPI Project Name: `ghazni-scope`
   - Owner: `bearuse`, Repository name: `ghazni-scope`
   - Workflow name: `release.yml`
   - Environment name: `pypi`
3. GitHub 저장소 → **Settings** → **Environments** → **New environment** → 이름 `pypi`.
4. GitHub 저장소 → **Settings** → **Secrets and variables** → **Actions** → **Variables** 탭 → **New repository variable**: 이름 `PYPI_PUBLISH`, 값 `true`.

그다음부터는 태그를 올릴 때마다 PyPI에도 올라갑니다. 토큰이나 비밀번호는 어디에도 저장하지 않습니다(GitHub이 그때그때 PyPI에 자기를 증명함).

## 4. 잘못됐을 때

- **"v… is released already"**(손으로 돌렸을 때): 그 버전은 이미 냈습니다. `__version__`과 변경 이력의 번호를 올립니다.
- **"tag v…, but the package says …"**: 태그와 `__version__`이 다릅니다. 태그를 지우고(`git push --delete origin v0.13.0`, `git tag -d v0.13.0`) 맞는 커밋에 다시 붙입니다.
- **"no section '## …'"**: `CHANGELOG.md`에 그 버전의 절이 없습니다.
- 같은 번호로 PyPI에 두 번 올릴 수는 없습니다. 잘못 올렸으면 번호를 올려 새로 냅니다.
