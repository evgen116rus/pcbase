param(
    [ValidateSet("Auto", "User", "Computer")]
    [string]$Mode = "Auto",
    [string]$Query = "",
    [switch]$AsKeyValue
)

[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$OutputEncoding = [System.Text.Encoding]::UTF8

$AdServer = "s05.kamaz.org"
$SearchBase = "dc=kamaz,dc=org"

function Format-AdUserObject {
    param($user)

    $lockDate = "Нет"
    if ($user.lockoutTime -and $user.lockoutTime -ne 0) {
        $lockDate = [DateTime]::FromFileTime($user.lockoutTime)
    } elseif ($user.AccountLockoutTime -and $user.AccountLockoutTime -ne 0) {
        $lockDate = [DateTime]::FromFileTime($user.AccountLockoutTime)
    }

    $pwdExpiry = "Бессрочно"
    $expiryVal = $user."msDS-UserPasswordExpiryTimeComputed"
    if ($expiryVal -and $expiryVal -ne 0 -and $expiryVal -ne 9223372036854775807) {
        $pwdExpiry = [DateTime]::FromFileTime($expiryVal)
    }

    $lastLog = "Никогда"
    if ($user.LastLogon -and $user.LastLogon -ne 0) {
        $lastLog = [DateTime]::FromFileTime($user.LastLogon)
    }

    $user | Select-Object `
        @{Label="Логин";              Expression={$_.sAMAccountName}},
        @{Label="ФИО";                Expression={$_.DisplayName}},
        @{Label="cN";                 Expression={$_.canonicalName}},
        @{Label="E-mail";             Expression={$_.mail}},
        @{Label="Имя ПК";             Expression={$_.extensionAttribute1}},
        @{Label="SID";                Expression={$_.SID}},
        @{Label="Телефон";            Expression={$_.telephoneNumber}},
        @{Label="Мобильный";          Expression={$_.mobile}},
        @{Label="табельный";          Expression={$_.employeeID}},
        @{Label="Код подр.";          Expression={$_.division}},
        @{Label="Расположение";       Expression={$_.physicalDeliveryOfficeName}},
        @{Label="Должность";          Expression={$_.title}},
        @{Label="Отдел";              Expression={$_.department}},
        @{Label="Организация";        Expression={$_.company}},
        @{Label="Дата блокировки";    Expression={$lockDate}},
        @{Label="Блок УЗ";            Expression={$_.LockedOut}},
        @{Label="Срок пароля (Дата)"; Expression={$pwdExpiry}},
        @{Label="Дата пароля (Set)";  Expression={$_.PasswordLastSet}},
        @{Label="Последний вход";     Expression={$lastLog}},
        @{Label="Дата создания";      Expression={$_.whenCreated}},
        @{Label="Комментарий";        Expression={$_.description}},
        @{Label="Статус УЗ (UAC)";    Expression={$_.userAccountControl}},
        @{Label="SIP";                Expression={$_."msRTCSIP-PrimaryUserAddress"}},
        @{Label="Руководитель";       Expression={$_.manager}}
}

function Format-AdComputerObject {
    param($comp)

    $status = if ($comp.Enabled) { "Активен" } else { "Отключен" }
    $lastLog = "Никогда"
    if ($comp.LastLogonDate) {
        $lastLog = $comp.LastLogonDate
    }

    $comp | Select-Object `
        @{Label="Имя ПК";            Expression={$_.Name}},
        @{Label="DNS имя";           Expression={$_.DNSHostName}},
        @{Label="Имя пользователя";  Expression={$_.extensionAttribute1}},
        @{Label="Статус УЗ";         Expression={$status}},
        @{Label="ОС";                Expression={$_.OperatingSystem}},
        @{Label="Версия ОС";         Expression={$_.OperatingSystemVersion}},
        @{Label="IPv4 адрес";        Expression={$_.IPv4Address}},
        @{Label="LastLogonDate";     Expression={$lastLog}},
        @{Label="Дата создания";     Expression={$_.whenCreated}},
        @{Label="Изменен";           Expression={$_.whenChanged}},
        @{Label="PasswordLastSet";   Expression={$_.PasswordLastSet}},
        @{Label="Расположение (OU)"; Expression={$_.DistinguishedName}},
        @{Label="Описание";          Expression={$_.Description}}
}

function Search-AdUserByQuery {
    param([string]$q, [switch]$Kv)
    $cleanQ = $q.Trim()
    if ([string]::IsNullOrWhiteSpace($cleanQ)) { return }
    $pattern = if ($cleanQ.EndsWith("*")) { $cleanQ } else { $cleanQ + "*" }

    $users = Get-ADUser -Server $AdServer -SearchBase $SearchBase `
        -Filter {(displayName -like $pattern) -or (sAMAccountName -like $pattern)} `
        -Properties *, msDS-UserPasswordExpiryTimeComputed, lockoutTime | Sort-Object DisplayName

    if ($null -eq $users) {
        if (-not $Kv) { Write-Host "Пользователь не найден." -ForegroundColor Yellow }
        return
    }

    foreach ($user in $users) {
        $obj = Format-AdUserObject $user
        if ($Kv) {
            foreach ($prop in $obj.PSObject.Properties) {
                Write-Output ("{0}={1}" -f $prop.Name, $prop.Value)
            }
            Write-Output "---USER_END---"
        } else {
            $obj | Format-List
            Write-Host "--- Обработан пользователь: $($user.sAMAccountName) ---" -ForegroundColor Cyan
        }
    }
}

function Search-AdComputerByQuery {
    param([string]$q, [switch]$Kv)
    $cleanQ = $q.Trim()
    if ([string]::IsNullOrWhiteSpace($cleanQ)) { return }

    $compName = $cleanQ.TrimStart('\')
    if ([string]::IsNullOrWhiteSpace($compName)) { return }
    $pattern = if ($compName.EndsWith("*")) { $compName } else { $compName + "*" }

    $computers = Get-ADComputer -Server $AdServer -SearchBase $SearchBase `
        -Filter {(Name -like $pattern) -or (DNSHostName -like $pattern)} `
        -Properties * | Sort-Object Name

    if ($null -eq $computers) {
        if (-not $Kv) { Write-Host "Компьютер не найден." -ForegroundColor Yellow }
        return
    }

    foreach ($comp in $computers) {
        $obj = Format-AdComputerObject $comp
        if ($Kv) {
            foreach ($prop in $obj.PSObject.Properties) {
                Write-Output ("{0}={1}" -f $prop.Name, $prop.Value)
            }
            Write-Output "---COMP_END---"
        } else {
            $obj | Format-List
            Write-Host "--- Обработан компьютер: $($comp.Name) ---" -ForegroundColor Cyan
        }
    }
}

if (-not [string]::IsNullOrWhiteSpace($Query)) {
    $isComp = ($Mode -eq "Computer") -or ($Mode -eq "Auto" -and $Query.TrimStart().StartsWith("\\"))
    if ($isComp) {
        Search-AdComputerByQuery -q $Query -Kv:$AsKeyValue
    } else {
        Search-AdUserByQuery -q $Query -Kv:$AsKeyValue
    }
    exit 0
}

do {
    $inputVal = Read-Host "Введите фамилию/username или \\ИмяПК (или Enter для выхода)"
    if ([string]::IsNullOrWhiteSpace($inputVal)) { break }

    if ($inputVal.TrimStart().StartsWith("\\")) {
        Search-AdComputerByQuery -q $inputVal
    } else {
        Search-AdUserByQuery -q $inputVal
    }
} while ($true)
