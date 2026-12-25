FROM mcr.microsoft.com/dotnet/sdk:10.0 AS build
WORKDIR /src
COPY collector/dotnet/*.csproj ./
RUN dotnet restore
COPY collector/dotnet/ ./
RUN dotnet publish -c Release --no-restore -o /out /p:UseAppHost=false

FROM mcr.microsoft.com/dotnet/runtime:10.0
WORKDIR /app
COPY --from=build /out/ ./
USER $APP_UID
ENTRYPOINT ["dotnet", "HomeClimate.Collector.dll"]
