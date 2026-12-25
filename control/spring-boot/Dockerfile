FROM maven:3.9.11-eclipse-temurin-21 AS build
WORKDIR /src
COPY control/spring-boot/pom.xml ./
RUN mvn --batch-mode --no-transfer-progress dependency:go-offline
COPY control/spring-boot/src/ ./src/
RUN mvn --batch-mode --no-transfer-progress verify

FROM eclipse-temurin:21-jre-jammy
RUN groupadd --gid 10001 climate && useradd --uid 10001 --gid climate --no-create-home climate
WORKDIR /app
COPY --from=build /src/target/manual-control-0.1.0.jar /app/control.jar
USER 10001:10001
ENTRYPOINT ["java", "-jar", "/app/control.jar", "--debug=false"]
