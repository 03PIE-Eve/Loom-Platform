# 每个外部样本来自固定的正式版本，下载后复核字节。
@{
    Module = 'org.loom.platform.observability'
    Asset = 'loom_platform_observability.pluginpkg'
    Version = '0.2.2'
    StateTransfer = $true
    Manifest = $false
    ContractsVariable = 'LOOM_PLATFORM_CONTRACTS'
    Samples = @(
        @{
            Name = 'first'
            Repository = 'Loom-Platform'
            Version = '0.2.1'
            Asset = 'loom_platform_observability.pluginpkg'
            Sha256 = 'cae37df5a24159cc2d763c78a871ecafb5207f67f2e98f8471cd3cd019222446'
        },
        @{
            Name = 'old'
            Repository = 'Loom-Platform'
            Version = '0.2.0'
            Asset = 'loom_platform_observability.pluginpkg'
            Sha256 = '6f11090753fb19fb2333909d1af7f012257c31f8dea2078a9439b9112350a530'
        },
        @{
            Name = 'permission'
            Repository = 'Loom-Platform'
            Version = '0.2.0'
            Asset = 'loom_platform_permission.pluginpkg'
            Sha256 = '146145d18fbd459ea6980da9f8ed665229ab471d730fa66d684a22936f87d184'
        },
        @{
            Name = 'capability'
            Repository = 'Loom-Platform'
            Version = '0.2.0'
            Asset = 'loom_platform_capability.pluginpkg'
            Sha256 = '25b4bc9c3f1dffda139e15b4cbc3d5d9b1acb6181e83a18ae6ba84c9db74ea4d'
        },
        @{
            Name = 'task'
            Repository = 'Loom-Platform'
            Version = '0.2.0'
            Asset = 'loom_platform_task.pluginpkg'
            Sha256 = '33a2e81b537bdfe39b3732659c6669e80359726d1a19b6a69db7d8398d9428fe'
        }
    )
}
